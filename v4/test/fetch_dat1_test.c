/*
 * The cache of a server of 2004: `make -C v4 test-download_dat1`. A server in here gives a whole
 * one to a client that has nothing. It says little at a time, mixes the pieces of several files,
 * cuts the connection and stays away, has something not, and packs its content anew.
 *
 *     1  CacheDownloadDat1 alone: every file is the disk's, in whatever order it comes
 *     2  the game's startup from it, and once more with answers that come late and not in their
 *        order (test/run_frame.h): what it has read is the same, and it asked for the same
 *
 * The cache: test/cache_2004.h.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "io/io_item.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/cache_download_dat1.h"
#include "platform/config.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"
#include "test/cache_2004.h"
#include "test/run_frame.h"
#include <arpa/inet.h>
#include <sys/socket.h>

#include <checksum.h>
#include <errno.h>
#include <fcntl.h>
#include <rscache.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    TABLES = 5,
    ARCHIVES = 9,
    AT_ONCE = 32, /* files that a client may have asked for and not got */
    PIECE = 500,
    WAITING = 512
};

/* ---- the disk, as it lies there ---- */

struct ByteBuffer
{
    uint8_t* data;
    int size; /* 0: there is none */
};

static FILE* g_dat;
static FILE* g_index[TABLES];

static void
open_disk(void)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s/main_file_cache.dat", old_cache_dir());
    g_dat = fopen(path, "rb");
    if( !g_dat )
        printf("no cache of 2004 at %s (test/cache_2004.h)\n", old_cache_dir());
    CHECK(g_dat);
    for( int i = 0; i < TABLES; i++ )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", old_cache_dir(), i);
        g_index[i] = fopen(path, "rb");
        CHECK(g_index[i]);
    }
}

static struct ByteBuffer
stored(
    int table,
    int file)
{
    uint8_t row[6];
    uint8_t sector[520];
    struct ByteBuffer b = { 0 };
    long at;

    if( fseek(g_index[table], file * 6L, SEEK_SET) != 0 || fread(row, 1, 6, g_index[table]) != 6 )
        return b;
    b.size = row[0] << 16 | row[1] << 8 | row[2];
    at = row[3] << 16 | row[4] << 8 | row[5];
    if( b.size == 0 || at == 0 )
        return (struct ByteBuffer){ 0 };
    b.data = malloc((size_t)b.size);
    for( int got = 0; got < b.size; )
    {
        int const now = b.size - got < 512 ? b.size - got : 512;

        CHECK(fseek(g_dat, at * 520L, SEEK_SET) == 0);
        CHECK(fread(sector, 1, (size_t)now + 8, g_dat) == (size_t)now + 8);
        memcpy(b.data + got, sector + 8, (size_t)now);
        got += now;
        at = sector[4] << 16 | sector[5] << 8 | sector[6];
    }
    return b;
}

/* ---- the server ---- */

struct Line /* one connection */
{
    int socket; /* -1: none */
    uint8_t in[4096];
    int in_count;
    uint8_t* out;
    int out_count;
    int sent;
    bool ends; /* when all is said */
};

static struct
{
    int port[2]; /* the web's, the files' */
    int listens[2];
    struct Line web[8];
    struct Line files;
    bool greeted;
    struct
    {
        int table;
        int file;
        int at;
        struct ByteBuffer is;
    } asked[WAITING]; /* and not said whole */
    int asked_count;

    bool true_sums;  /* as a real one names them, so that what is kept can be told to be right */
    int changed;     /* with those: this archive has another sum. 0: none */
    int sum_of_sums; /* another one each time that it has packed its content */
    int most;        /* bytes a turn */
    int cut_after;   /* bytes of the files' connection. 0: never */
    bool twice;      /* a piece comes again now and then, the last of a file too */
    int away_turns;
    int missing_table; /* it says of this one that it has it not */
    int missing_file;
    /* counted */
    int away;
    int said;
    int cuts;
    int files_asked;
    int most_asked;
    int got[ARCHIVES];
    uint32_t dice;
} g_s;

static uint32_t
dice(uint32_t below)
{
    g_s.dice = g_s.dice * 1664525u + 1013904223u;
    return (g_s.dice >> 12) % below;
}

static int
sum_of(int archive)
{
    if( g_s.true_sums )
    {
        struct ByteBuffer const b = stored(0, archive);
        int const sum = (int)RSCache_Crc32Buffer(b.data, (size_t)b.size);

        free(b.data);
        return archive == 0 ? 0 : sum + (archive == g_s.changed);
    }
    return archive == 0 ? 0 : 1000 * archive + g_s.sum_of_sums;
}

static int
listen_on_any(int* port)
{
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t size = sizeof(at);
    int const s = socket(AF_INET, SOCK_STREAM, 0);

    CHECK(s >= 0);
    CHECK(bind(s, (struct sockaddr*)&at, sizeof(at)) == 0);
    CHECK(listen(s, 16) == 0);
    CHECK(getsockname(s, (struct sockaddr*)&at, &size) == 0);
    (void)fcntl(s, F_SETFL, O_NONBLOCK);
    *port = ntohs(at.sin_port);
    return s;
}

static void
close_line(struct Line* l)
{
    if( l->socket >= 0 )
        close(l->socket);
    free(l->out);
    *l = (struct Line){ .socket = -1 };
}

static void
say(
    struct Line* l,
    void const* bytes,
    int count)
{
    l->out = realloc(l->out, (size_t)(l->out_count + count));
    memcpy(l->out + l->out_count, bytes, (size_t)count);
    l->out_count += count;
}

static void
forget_asked(void)
{
    for( int i = 0; i < g_s.asked_count; i++ )
        free(g_s.asked[i].is.data);
    g_s.asked_count = 0;
    g_s.greeted = false;
}

static void
answer_web(struct Line* l)
{
    static char const* const k_names[ARCHIVES] = {
        "crc",         "title",    "config",  "interface", "media",
        "versionlist", "textures", "wordenc", "sounds",
    };
    char path[64] = "";
    char head[96];
    struct ByteBuffer b = { 0 };
    uint8_t sums[ARCHIVES * 4];

    l->ends = true;
    CHECK(sscanf((char const*)l->in, "GET /%63s", path) == 1);
    for( int i = 0; i < ARCHIVES; i++ )
    {
        size_t const length = strlen(k_names[i]);

        for( int byte = 0; byte < 4; byte++ )
            sums[i * 4 + byte] = (uint8_t)(sum_of(i) >> (24 - byte * 8));
        if( strncmp(path, k_names[i], length) != 0 )
            continue;
        g_s.got[i]++;
        /* By an old sum it is not there. */
        if( i > 0 && atoi(path + length) == sum_of(i) )
            b = stored(0, i);
    }
    if( strcmp(path, "crc") == 0 )
        b = (struct ByteBuffer){ memcpy(malloc(sizeof(sums)), sums, sizeof(sums)), sizeof(sums) };
    snprintf(
        head,
        sizeof(head),
        "HTTP/1.1 %s\r\nContent-Length: %d\r\n\r\n",
        b.size ? "200 OK" : "404 Not Found",
        b.size);
    say(l, head, (int)strlen(head));
    say(l, b.data, b.size);
    free(b.data);
}

/* A greeting of one byte; then four for each file: the table less one, the number, how urgent. */
static void
hear_files(struct Line* l)
{
    int at = 0;

    if( !g_s.greeted && l->in_count > 0 )
    {
        CHECK(l->in[at++] == 15);
        say(l, "\0\0\0\0\0\0\0\0", 8);
        g_s.greeted = true;
    }
    for( ; g_s.greeted && at + 4 <= l->in_count; at += 4 )
    {
        int const table = l->in[at] + 1;
        int const file = l->in[at + 1] << 8 | l->in[at + 2];

        CHECK(table > 0 && table < TABLES);
        CHECK(l->in[at + 3] <= 2);
        for( int i = 0; i < g_s.asked_count; i++ )
            CHECK(g_s.asked[i].table != table || g_s.asked[i].file != file); /* once */
        CHECK(g_s.asked_count < AT_ONCE);
        g_s.asked[g_s.asked_count].table = table;
        g_s.asked[g_s.asked_count].file = file;
        g_s.asked[g_s.asked_count].at = 0;
        g_s.asked[g_s.asked_count].is = table == g_s.missing_table && file == g_s.missing_file
                                            ? (struct ByteBuffer){ 0 }
                                            : stored(table, file);
        g_s.asked_count++;
        g_s.files_asked++;
        g_s.most_asked = g_s.asked_count > g_s.most_asked ? g_s.asked_count : g_s.most_asked;
    }
    memmove(l->in, l->in + at, (size_t)(l->in_count - at));
    l->in_count -= at;
}

/* One piece of any file that was asked for. */
static void
say_piece(struct Line* l)
{
    int const i = (int)dice((uint32_t)g_s.asked_count);
    int const size = g_s.asked[i].is.size;
    int const at = g_s.asked[i].at;
    int const count = size - at < PIECE ? size - at : PIECE;
    uint8_t const head[6] = {
        (uint8_t)(g_s.asked[i].table - 1),
        (uint8_t)(g_s.asked[i].file >> 8),
        (uint8_t)g_s.asked[i].file,
        (uint8_t)(size >> 8),
        (uint8_t)size,
        (uint8_t)(at / PIECE),
    };

    CHECK(size < 65536);
    for( int times = g_s.twice && dice(3) == 0 ? 2 : 1; times > 0; times-- )
    {
        say(l, head, sizeof(head));
        say(l, g_s.asked[i].is.data + at, count);
    }
    g_s.asked[i].at += count;
    if( g_s.asked[i].at < size )
        return;
    free(g_s.asked[i].is.data);
    g_s.asked[i] = g_s.asked[--g_s.asked_count];
}

/* False: it is over. */
static bool
step_line(
    struct Line* l,
    int most)
{
    ssize_t const count =
        recv(l->socket, l->in + l->in_count, sizeof(l->in) - 1 - (size_t)l->in_count, 0);
    int left = l->out_count - l->sent;
    ssize_t said;

    if( count == 0 || (count < 0 && errno != EAGAIN) )
        return false;
    l->in_count += count > 0 ? (int)count : 0;
    left = left < most ? left : most;
    said = left > 0 ? send(l->socket, l->out + l->sent, (size_t)left, 0) : 0;
    if( said < 0 && errno != EAGAIN )
        return false;
    l->sent += said > 0 ? (int)said : 0;
    return !(l->ends && l->sent == l->out_count);
}

static void
serve_web(void)
{
    for( int i = 0; i < 8; i++ )
    {
        struct Line* const l = &g_s.web[i];

        if( l->socket < 0 )
        {
            l->socket = accept(g_s.listens[0], NULL, NULL);
            if( l->socket < 0 )
                continue;
            (void)fcntl(l->socket, F_SETFL, O_NONBLOCK);
        }
        if( !step_line(l, 1 + (int)dice((uint32_t)g_s.most)) )
        {
            close_line(l);
            continue;
        }
        l->in[l->in_count] = '\0';
        if( !l->ends && strstr((char const*)l->in, "\r\n\r\n") )
            answer_web(l);
    }
}

static void
serve_files(void)
{
    struct Line* const l = &g_s.files;
    int before;

    if( g_s.away > 0 && --g_s.away == 0 )
        g_s.said = 0;
    if( l->socket < 0 )
    {
        int const came = accept(g_s.listens[1], NULL, NULL);

        if( came >= 0 && g_s.away > 0 )
            close(came);
        else if( came >= 0 )
        {
            (void)fcntl(came, F_SETFL, O_NONBLOCK);
            l->socket = came;
        }
        return;
    }
    before = l->sent;
    if( !step_line(l, 1 + (int)dice((uint32_t)g_s.most)) )
    {
        close_line(l);
        forget_asked();
        return;
    }
    g_s.said += l->sent - before;
    hear_files(l);
    while( g_s.asked_count > 0 && l->out_count - l->sent < g_s.most )
        say_piece(l);
    if( g_s.cut_after && g_s.said > g_s.cut_after )
    {
        close_line(l);
        forget_asked();
        g_s.cuts++;
        g_s.away = g_s.away_turns;
        g_s.said = 0;
    }
}

static void
serve(void)
{
    serve_web();
    serve_files();
}

static void
start_server(void)
{
    g_s.dice = 4711;
    g_s.most = 60000;
    g_s.missing_table = -1;
    for( int i = 0; i < 2; i++ )
        g_s.listens[i] = listen_on_any(&g_s.port[i]);
    for( int i = 0; i < 8; i++ )
        g_s.web[i].socket = -1;
    g_s.files.socket = -1;
}

/* ---- CacheDownloadDat1 alone ---- */

static struct ToriRS_IOItem
read_of(
    int table,
    int file,
    int how)
{
    struct ToriRS_IOItem item = { .kind = TORIRS_IOK_CACHE };

    item.u.cache.table_id = table;
    item.u.cache.archive_id = file;
    item.u.cache.flags = how;
    return item;
}

/* What the disk's own reader makes of it. */
static struct RSCache_Dat1Disk* g_disk;

static void
check_answer(
    struct ToriRS_IOItem* item,
    int table,
    int file)
{
    struct RSCache_Dat1DiskArchive* const is = item->data;
    struct RSCache_Dat1DiskArchive* const should =
        RSCache_Dat1DiskArchiveNewLoad(g_disk, table, file);

    CHECK((is != NULL) == (should != NULL && should->data_size > 0));
    if( is )
    {
        CHECK(item->error_code == 0);
        CHECK(is->data_size == should->data_size);
        CHECK(memcmp(is->data, should->data, (size_t)is->data_size) == 0);
        CHECK(is->table_id == table);
        CHECK(is->archive_id == file);
        CHECK(is->format == should->format);
    }
    RSCache_Dat1DiskArchiveFree(is);
    RSCache_Dat1DiskArchiveFree(should);
}

static char const* g_keep_in = ""; /* a directory of the test's own */

static struct CacheDownloadDat1*
new_client(void)
{
    return CacheDownloadDat1_New(&(struct CacheDownloadDat1Source){ .host = "127.0.0.1",
                                                                    .game_port = g_s.port[1],
                                                                    .web_port = g_s.port[0],
                                                                    .keep_in = g_keep_in });
}

static void
wait_for(
    struct CacheDownloadDat1* f,
    struct ToriRS_IOItem* item)
{
    uint64_t const until = PlatformWindow_Ticks64() + 40000;

    while( !CacheDownloadDat1_AnswerRead(f, item) )
    {
        serve();
        CacheDownloadDat1_PumpNetwork(f);
        CHECK(PlatformWindow_Ticks64() < until);
    }
}

static int
file_count(int table)
{
    CHECK(fseek(g_index[table], 0, SEEK_END) == 0);
    return (int)(ftell(g_index[table]) / 6);
}

/* Many of each table, all wanted together, looked for in another order. */
static void
test_files(void)
{
    enum
    {
        SOME = 400
    };
    static struct
    {
        struct ToriRS_IOItem item;
        int table;
        int file;
        bool has;
    } reads[SOME];
    struct CacheDownloadDat1* const f = new_client();
    uint64_t const until = PlatformWindow_Ticks64() + 60000;
    int count = 0;
    int left;

    g_s.twice = true;
    g_s.cut_after = 200000;
    g_s.away_turns = 50;
    for( int table = 1; table < TABLES && count < SOME; table++ )
        for( int i = 0; i < SOME / 4; i++ )
        {
            int const file = i * file_count(table) / (SOME / 4);
            struct ByteBuffer const b = stored(table, file);
            bool twice = false;

            for( int k = 0; k < count; k++ )
                twice |= reads[k].table == table && reads[k].file == file;
            if( !twice && b.size > 0 )
            {
                reads[count].item = read_of(table, file, 0);
                reads[count].table = table;
                reads[count++].file = file;
            }
            free(b.data);
        }
    for( left = count; left > 0; )
    {
        int const i = (int)dice((uint32_t)count);

        if( !reads[i].has && CacheDownloadDat1_AnswerRead(f, &reads[i].item) )
        {
            check_answer(&reads[i].item, reads[i].table, reads[i].file);
            reads[i].has = true;
            left--;
        }
        serve();
        CacheDownloadDat1_PumpNetwork(f);
        CHECK(PlatformWindow_Ticks64() < until);
    }
    CHECK(g_s.cuts > 0);
    CHECK(g_s.most_asked == AT_ONCE);
    CacheDownloadDat1_Free(f);
    printf(
        "ok   %d files, some pieces twice, %d cuts, never more than %d asked for\n",
        count,
        g_s.cuts,
        AT_ONCE);
    g_s.cut_after = 0;
    g_s.twice = false;
}

static void
test_archives(void)
{
    struct CacheDownloadDat1* const f = new_client();

    for( int i = 1; i < ARCHIVES; i++ )
    {
        struct ToriRS_IOItem item = read_of(0, i, 0);

        wait_for(f, &item);
        check_answer(&item, 0, i);
    }
    /* A second time it is not asked for. */
    memset(g_s.got, 0, sizeof(g_s.got));
    for( int i = 1; i < ARCHIVES; i++ )
    {
        struct ToriRS_IOItem item = read_of(0, i, 0);

        CHECK(CacheDownloadDat1_AnswerRead(f, &item));
        check_answer(&item, 0, i);
        CHECK(g_s.got[i] == 0);
    }
    CacheDownloadDat1_Free(f);
    printf("ok   the archives, each once\n");
}

static void
check_sums(struct CacheDownloadDat1* f)
{
    struct ToriRS_IOItem item = read_of(0, 0, 0);
    struct RSCache_Dat1DiskArchive* is;

    wait_for(f, &item);
    is = item.data;
    CHECK(is && is->data_size == ARCHIVES * 4);
    for( int i = 0; i < ARCHIVES; i++ )
    {
        uint8_t const* const b = (uint8_t const*)is->data + i * 4;

        CHECK((b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]) == sum_of(i));
    }
    RSCache_Dat1DiskArchiveFree(is);
}

/* It packs its content while a client has the old sums: the login needs the new ones, and an
 * archive is asked for by them. */
static void
test_new_sums(void)
{
    struct CacheDownloadDat1* const f = new_client();
    struct ToriRS_IOItem item = read_of(0, 1, 0);

    check_sums(f);
    g_s.sum_of_sums++;
    wait_for(f, &item);
    check_answer(&item, 0, 1);
    g_s.sum_of_sums++;
    check_sums(f);
    CacheDownloadDat1_Free(f);
    printf("ok   sums that change\n");
}

static void
test_maps_and_missing(void)
{
    struct CacheDownloadDat1* const f = new_client();
    struct ToriRS_IOItem ground = read_of(4, 50 << 8 | 50, TORIRS_IO_CACHE_DAT1_MAP_TERRAIN);
    struct ToriRS_IOItem locs = read_of(4, 50 << 8 | 50, TORIRS_IO_CACHE_DAT1_MAP_SCENERY);
    struct ToriRS_IOItem nowhere = read_of(4, 1 << 8 | 1, TORIRS_IO_CACHE_DAT1_MAP_TERRAIN);
    struct ToriRS_IOItem gone = read_of(1, 17, 0);
    struct RSCache_Dat1DiskArchive* a;
    struct RSCache_Dat1DiskArchive* b;

    wait_for(f, &ground);
    wait_for(f, &locs);
    a = ground.data;
    b = locs.data;
    CHECK(a && b);
    CHECK(a->archive_id != b->archive_id);
    check_answer(&ground, 4, a->archive_id);
    check_answer(&locs, 4, b->archive_id);
    wait_for(f, &nowhere);
    CHECK(!nowhere.data && nowhere.error_code != 0);
    g_s.missing_table = 1;
    g_s.missing_file = 17;
    wait_for(f, &gone);
    CHECK(!gone.data && gone.error_code != 0);
    g_s.missing_table = -1;
    CacheDownloadDat1_Free(f);
    printf("ok   maps by their square, and what is not there\n");
}

/* ---- what is kept ---- */

enum
{
    KEPT_FILES = 60
};

/* All archives and some files, by a client that has just been started. How many files it asked
 * for; the archives are counted in g_s.got. */
static int
read_some(void)
{
    struct CacheDownloadDat1* const f = new_client();

    memset(g_s.got, 0, sizeof(g_s.got));
    g_s.files_asked = 0;
    for( int i = 1; i < ARCHIVES; i++ )
    {
        struct ToriRS_IOItem item = read_of(0, i, 0);

        wait_for(f, &item);
        check_answer(&item, 0, i);
    }
    for( int i = 0; i < KEPT_FILES; i++ )
    {
        int const table = 1 + i % (TABLES - 1);
        struct ToriRS_IOItem item = read_of(table, i, 0);

        wait_for(f, &item);
        check_answer(&item, table, i);
    }
    CacheDownloadDat1_Free(f);
    return g_s.files_asked;
}

static int
archives_got(void)
{
    int count = 0;

    for( int i = 1; i < ARCHIVES; i++ )
        count += g_s.got[i];
    return count;
}

static void
remove_kept(char const* dir)
{
    static char const* const k_ends[] = { "main_file_cache.dat",  "main_file_cache.idx0",
                                          "main_file_cache.idx1", "main_file_cache.idx2",
                                          "main_file_cache.idx3", "main_file_cache.idx4",
                                          "ondemand.stamp" };
    char path[1200];

    for( size_t i = 0; i < sizeof(k_ends) / sizeof(k_ends[0]); i++ )
    {
        snprintf(path, sizeof(path), "%s/%s", dir, k_ends[i]);
        (void)unlink(path);
    }
    CHECK(rmdir(dir) == 0);
}

static void
test_kept(void)
{
    char root[] = "/tmp/v4_kept_dat1_XXXXXX";
    char dir[64];
    char path[128];
    uint8_t other[36] = { 1 };
    FILE* file;
    int asked;

    CHECK(mkdtemp(root));
    snprintf(dir, sizeof(dir), "%s/rs2/world", root); /* neither is there yet */
    g_keep_in = dir;
    g_s.true_sums = true;
    asked = read_some();
    CHECK(asked > KEPT_FILES / 2);
    CHECK(archives_got() == ARCHIVES - 1);
    /* What no server has is asked for each time: that it is not there is not kept. */
    asked = read_some();
    CHECK(asked < KEPT_FILES / 4);
    CHECK(archives_got() == 0);
    CHECK(g_s.got[0] == 1);
    printf("ok   a second start: the sums, %d of %d files, and no archive\n", asked, KEPT_FILES);

    /* One archive is another one: it alone is fetched, each time, for this server's sum of it is
     * wrong and so it is not kept. And v3 is told not to trust what lies here. */
    snprintf(path, sizeof(path), "%s/ondemand.stamp", dir);
    file = fopen(path, "wb");
    CHECK(file && fwrite(other, sizeof(other), 1, file) == 1);
    fclose(file);
    g_s.changed = 2;
    CHECK(read_some() == asked);
    CHECK(archives_got() == 1 && g_s.got[2] == 1);
    CHECK(access(path, F_OK) != 0);
    g_s.changed = 0;
    printf("ok   the server has packed one archive anew: that one is fetched\n");

    /* The disk was full, or it is broken: each byte of the second half is another. */
    snprintf(path, sizeof(path), "%s/main_file_cache.dat", dir);
    file = fopen(path, "r+b");
    CHECK(file && fseek(file, 0, SEEK_END) == 0);
    for( long at = ftell(file) / 2, end = ftell(file); at < end; at++ )
    {
        int byte;

        CHECK(fseek(file, at, SEEK_SET) == 0);
        byte = fgetc(file);
        CHECK(fseek(file, at, SEEK_SET) == 0);
        CHECK(fputc(byte ^ 0x55, file) != EOF);
    }
    fclose(file);
    CHECK(read_some() + archives_got() > asked);
    CHECK(read_some() == asked);
    CHECK(archives_got() == 0);
    printf("ok   what is broken is fetched again, and kept again\n");
    remove_kept(dir);
    *strrchr(dir, '/') = '\0';
    CHECK(rmdir(dir) == 0);
    CHECK(rmdir(root) == 0);
    g_keep_in = "";

    g_keep_in = "/dev/null/nowhere";
    CHECK(read_some() > KEPT_FILES / 2);
    CHECK(archives_got() == ARCHIVES - 1);
    g_keep_in = "";
    g_s.true_sums = false;
    printf("ok   where nothing can be written all is fetched\n");
}

/* ---- the game's startup ---- */

static struct PlatformX* g_px;
static struct PlatformConfig g_config;

static void
pump_platform(struct IoQueue* io)
{
    serve();
    PlatformX_PumpIO(g_px, io);
}

static bool g_late;

static void
pump(struct IoQueue* io)
{
    if( g_late )
        (void)pump_late(io, pump_platform);
    else
        pump_platform(io);
}

struct Started
{
    int frames;
    int files_asked;
    int components; /* a sum over what was read */
    int sequences;
};

static struct Started
start_game(
    char const* manifest,
    bool late)
{
    char* argv[] = { "fetch_dat1", "--manifest", (char*)manifest, "--renderer", "null" };
    struct Started is = { 0 };
    uint64_t const until = PlatformWindow_Ticks64() + 90000;
    struct GameCore* core;

    g_late = late;
    g_pumps = pump;
    g_late_answer_count = 0;
    g_s.files_asked = 0;
    CHECK(PlatformConfig_ReadCommandLine(&g_config, 5, argv));
    g_px = PlatformX_Open(&g_config);
    CHECK(g_px);
    core = GameCore_New(&g_config.game, PlatformX_GetHost(g_px));
    while( core->starting )
    {
        uint64_t const began = PlatformX_CollectInput(
            g_px, GameCore_CommandBus(core), GameCore_GetNetwork(core), GameCore_GetCycle(core));

        serve();
        run_frame(core, began, began + 20000);
        is.frames++;
        CHECK(PlatformWindow_Ticks64() < until);
    }
    is.files_asked = g_s.files_asked;
    for( int place = 0; place < 20000; place++ )
        is.components += Configs_TranslateComponentId(core->configs, place) >> 16;
    for( int id = 0; id < 1000; id++ )
        is.sequences += Configs_Seq(core->configs, id)->info.frame_count * (id + 1);
    free_game(core);
    PlatformX_Close(g_px);
    PlatformConfig_Free(&g_config);
    return is;
}

static void
test_startup(void)
{
    char path[] = "/tmp/v4_fetch_dat1_XXXXXX";
    char kept[] = "/tmp/v4_kept_dat1_XXXXXX";
    char dir_line[128]; /* a manifest has the one line, or the other */
    char source_line[128];
    char port[2][32];
    char const* const lines[] = { dir_line, source_line,         "host=127.0.0.1", port[0],
                                  port[1],  "ws_host=127.0.0.1", "user=",          "pass=" };
    struct Started at_once;
    struct Started late;
    struct Started again;
    int const file = mkstemp(path);

    CHECK(file >= 0);
    close(file);
    snprintf(port[0], sizeof(port[0]), "port=%d", g_s.port[1]);
    snprintf(port[1], sizeof(port[1]), "ws_port=%d", g_s.port[0]);
    snprintf(dir_line, sizeof(dir_line), "dir=\nsource=ondemand");
    snprintf(source_line, sizeof(source_line), "source=ondemand\ndir=");
    CHECK(write_old_manifest(path, lines, 8));
    at_once = start_game(path, false);
    late = start_game(path, true);
    CHECK(mkdtemp(kept));
    snprintf(dir_line, sizeof(dir_line), "dir=%s\nsource=ondemand", kept);
    snprintf(source_line, sizeof(source_line), "source=ondemand\ndir=%s", kept);
    CHECK(write_old_manifest(path, lines, 8));
    g_s.true_sums = true;
    CHECK(start_game(path, false).files_asked == at_once.files_asked);
    again = start_game(path, false);
    g_s.true_sums = false;
    remove_kept(kept);
    unlink(path);
    CHECK(again.files_asked == 0);
    CHECK(again.components == at_once.components);
    CHECK(again.sequences == at_once.sequences);
    CHECK(at_once.components > 0 && at_once.sequences > 0);
    CHECK(at_once.components == late.components);
    CHECK(at_once.sequences == late.sequences);
    CHECK(at_once.files_asked == late.files_asked);
    printf(
        "ok   the startup: %d files, %d frames, %d with late answers; with all of it kept %d\n",
        at_once.files_asked,
        at_once.frames,
        late.frames,
        again.frames);
}

int
main(void)
{
    (void)signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    open_disk();
    g_disk = RSCache_Dat1DiskNewFromDirectory(old_cache_dir());
    CHECK(g_disk);
    start_server();
    test_archives();
    test_new_sums();
    test_files();
    test_maps_and_missing();
    test_kept();
    test_startup();
    printf("fetch_dat1: PASS\n");
    return 0;
}
