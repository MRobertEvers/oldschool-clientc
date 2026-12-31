#include "platform/fetch_dat1.h"

#include "io/io_item.h"
#include "log/torirs_log.h"
#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "platform/http_get.h"
#include "platform/platform_window.h"
#include "platform/platform_x_io_jag.h"
#include "platform/sockstream.h"
#include <datatypes/mapsquares.h>
#include <rscache_alloc.h>

#include <assert.h>
#include <filelist.h>
#include <rscache.h>
#include <stdio.h>
#include <string.h>

enum
{
    USUAL_GAME_PORT = 43594,
    USUAL_WEB_PORT = 80,
    ARCHIVES = 9, /* from 1 on */
    SUMS = 9,
    AGAIN_MS = 1000,
    CONNECT_MS = 5000,
    SILENT_MS = 15000,
    /* Files that are on their way at the same time: some 100 KB, for what is asked for next is
     * behind them. */
    FILES_AT_ONCE = 32,
    PIECE = 500,
    HELLO_FILES = 15, /* the first byte: this connection is for files */
    HELLO_REPLY = 8,
    URGENT = 2,
};

/* ---- an archive, or the list of the sums ---- */

struct Archive
{
    struct HttpGet* get; /* NULL: it is not on its way */
    uint64_t again_ms;   /* not before then */
    bool wanted;
    bool here;
    bool missing; /* the server has it not */
    char* bytes;
    int size;
};

/* ---- a file of the other tables ---- */

enum FileState
{
    FILE_WANTED,
    FILE_ASKED,
    FILE_HERE,
    FILE_MISSING
};

struct File
{
    int table;
    int file;
    enum FileState state;
    char* bytes;
    int size; /* 0: not said yet */
    int got;
};

struct FetchDat1
{
    char host[256];
    int game_port;
    int web_port;
    bool models_in_archive;

    struct Archive sums; /* /crc */
    int32_t sum[SUMS];
    bool sums_known;
    bool sums_asked; /* and not answered yet */
    struct Archive archives[ARCHIVES];
    struct RSCache_MapSquares* maps; /* which file is which map: in the version list */
    struct PlatformXIOJag* models;   /* 225's archive, unpacked */

    /* ---- the connection for files ---- */
    struct SockStream* stream; /* NULL: there is none */
    enum LinkState
    {
        LINK_CONNECTING,
        LINK_GREETING,
        LINK_OPEN
    } link;
    int greeting_left;
    uint64_t again_ms;
    uint64_t moved_ms;
    struct File* files; /* in the order in which they were asked for */
    int file_count;
    int file_cap;
    uint8_t out[FILES_AT_ONCE * 4];
    int out_count;
    uint8_t head[6]; /* of a piece */
    int head_count;
    int piece_file; /* -1: a head is read */
    int piece_at;
    int piece_left;
};

struct FetchDat1*
FetchDat1_New(struct FetchDat1From const* from)
{
    struct FetchDat1* const f = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*f));

    assert(f);
    assert(from);
    assert(from->host);
    snprintf(f->host, sizeof(f->host), "%s", from->host);
    f->game_port = from->game_port > 0 ? from->game_port : USUAL_GAME_PORT;
    f->web_port = from->web_port > 0 ? from->web_port : USUAL_WEB_PORT;
    f->models_in_archive = from->models_in_archive;
    f->piece_file = -1;
    (void)sockstream_init();
    return f;
}

static void
free_archive(struct Archive* a)
{
    HttpGet_Free(a->get);
    ToriMem_Free(ToriMem_Process(), a->bytes);
    memset(a, 0, sizeof(*a));
}

static void
close_stream(struct FetchDat1* f)
{
    if( !f->stream )
        return;
    sockstream_close(f->stream);
    sockstream_free(f->stream);
    f->stream = NULL;
}

void
FetchDat1_Free(struct FetchDat1* f)
{
    if( !f )
        return;
    close_stream(f);
    free_archive(&f->sums);
    for( int i = 0; i < ARCHIVES; i++ )
        free_archive(&f->archives[i]);
    for( int i = 0; i < f->file_count; i++ )
        ToriMem_Free(ToriMem_Net(), f->files[i].bytes);
    ToriMem_Free(ToriMem_Net(), f->files);
    RSCache_MapSquaresFree(f->maps);
    PlatformXIOJag_Free(f->models);
    ToriMem_Free(ToriMem_Net(), f);
}

/* ---- by HTTP ---- */

/* True: it is over; `a->bytes` NULL then: nothing usable came. */
static bool
step_get(
    struct FetchDat1* f,
    struct Archive* a,
    char const* path)
{
    if( !a->get )
    {
        if( PlatformWindow_Ticks64() < a->again_ms )
            return false;
        a->get = HttpGet_New(f->host, f->web_port, path);
    }
    if( !HttpGet_Step(a->get) )
        return false;
    ToriMem_Free(ToriMem_Process(), a->bytes);
    a->bytes = HttpGet_TakeBody(a->get, &a->size);
    HttpGet_Free(a->get);
    a->get = NULL;
    a->again_ms = PlatformWindow_Ticks64() + AGAIN_MS;
    return true;
}

static void
step_sums(struct FetchDat1* f)
{
    uint8_t const* at;

    if( !f->sums.wanted || !step_get(f, &f->sums, "/crc") || !f->sums.bytes ||
        f->sums.size < SUMS * 4 )
        return;
    at = (uint8_t const*)f->sums.bytes;
    for( int i = 0; i < SUMS; i++, at += 4 )
    {
        int32_t const sum =
            (int32_t)((uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3]);

        /* It has another one by now: that is asked for by its new name. */
        if( sum != f->sum[i] )
            f->archives[i].missing = false;
        f->sum[i] = sum;
    }
    f->sums_known = true;
    f->sums.wanted = false;
}

/* What has to be read in one before anything else is asked for: which file is which map, and 225's
 * models. */
static void
open_archive(
    struct FetchDat1* f,
    int number)
{
    struct Archive* const a = &f->archives[number];
    struct RSCache_FileListDat* files;
    int at;

    if( number != RSCACHE_DAT1_CONFIG_VERSION_LIST )
        return;
    if( f->models_in_archive )
    {
        f->models = PlatformXIOJag_New(a->bytes, a->size);
        if( !f->models )
            TORIRS_ERR("torirs4: the server's archive of models is none\n");
        return;
    }
    files = RSCache_FileListDatNewFromDecode(a->bytes, a->size);
    at = files ? RSCache_FileListDatFindFileByName(files, "map_index") : -1;
    if( at >= 0 )
        f->maps = RSCache_MapSquaresNewDecode(files->files[at], files->file_sizes[at]);
    else
        TORIRS_ERR("torirs4: the server's version list has no maps\n");
    RSCache_FileListDatFree(files);
}

static void
step_archive(
    struct FetchDat1* f,
    int number)
{
    static char const* const k_names[ARCHIVES] = {
        "", "title", "config", "interface", "media", "versionlist", "textures", "wordenc", "sounds",
    };
    struct Archive* const a = &f->archives[number];
    bool const is_models = f->models_in_archive && number == RSCACHE_DAT1_CONFIG_VERSION_LIST;
    char path[64];

    if( !a->wanted || a->here || a->missing )
        return;
    snprintf(
        path, sizeof(path), "/%s%d", is_models ? "models" : k_names[number], (int)f->sum[number]);
    if( !step_get(f, a, path) )
        return;
    a->here = a->bytes != NULL;
    if( a->here )
        open_archive(f, number);
    else
    {
        /* Packed anew since the sums were read; or it is really not there. */
        a->missing = true;
        f->sums.wanted = true;
    }
}

/* ---- the connection for files ---- */

static struct File*
find_file(
    struct FetchDat1* f,
    int table,
    int file)
{
    for( int i = 0; i < f->file_count; i++ )
        if( f->files[i].table == table && f->files[i].file == file )
            return &f->files[i];
    return NULL;
}

static void
want_file(
    struct FetchDat1* f,
    int table,
    int file)
{
    if( f->file_count == f->file_cap )
    {
        f->file_cap = f->file_cap ? f->file_cap * 2 : 64;
        f->files =
            ToriMem_Realloc(ToriMem_Net(), f->files, (size_t)f->file_cap * sizeof(*f->files));
        assert(f->files);
    }
    f->files[f->file_count++] = (struct File){ .table = table, .file = file };
}

/* The order stays. */
static void
drop_file(
    struct FetchDat1* f,
    struct File* file)
{
    int const at = (int)(file - f->files);

    ToriMem_Free(ToriMem_Net(), file->bytes);
    memmove(file, file + 1, (size_t)(f->file_count - at - 1) * sizeof(*file));
    f->file_count--;
    if( f->piece_file > at )
        f->piece_file--;
}

/* Whatever was on its way is asked for again. */
static void
lose_link(struct FetchDat1* f)
{
    close_stream(f);
    f->again_ms = PlatformWindow_Ticks64() + AGAIN_MS;
    f->out_count = f->head_count = 0;
    f->piece_file = -1;
    for( int i = 0; i < f->file_count; i++ )
        if( f->files[i].state == FILE_ASKED )
        {
            ToriMem_Free(ToriMem_Net(), f->files[i].bytes);
            f->files[i].bytes = NULL;
            f->files[i].size = f->files[i].got = 0;
            f->files[i].state = FILE_WANTED;
        }
}

static int
count_files(
    struct FetchDat1 const* f,
    enum FileState state)
{
    int count = 0;

    for( int i = 0; i < f->file_count; i++ )
        count += f->files[i].state == state;
    return count;
}

/* The oldest first, and only so many at once. */
static void
ask_for_files(struct FetchDat1* f)
{
    int asked = count_files(f, FILE_ASKED);

    for( int i = 0; i < f->file_count && asked < FILES_AT_ONCE; i++ )
    {
        struct File* const file = &f->files[i];

        if( file->state != FILE_WANTED || f->out_count + 4 > (int)sizeof(f->out) )
            continue;
        f->out[f->out_count++] = (uint8_t)(file->table - 1); /* the archives are not counted here */
        f->out[f->out_count++] = (uint8_t)(file->file >> 8);
        f->out[f->out_count++] = (uint8_t)file->file;
        f->out[f->out_count++] = URGENT;
        file->state = FILE_ASKED;
        asked++;
    }
}

/* False: what came makes no sense. */
static bool
begin_piece(struct FetchDat1* f)
{
    uint8_t const* const h = f->head;
    struct File* const file = find_file(f, h[0] + 1, h[1] << 8 | h[2]);
    int const size = h[3] << 8 | h[4];
    int const at = h[5] * PIECE;

    f->head_count = 0;
    if( !file || file->state != FILE_ASKED || (file->size > 0 && file->size != size) ||
        (size > 0 && at >= size) )
        return false;
    if( size == 0 )
    {
        file->state = FILE_MISSING;
        return true;
    }
    if( file->size == 0 )
    {
        file->size = size;
        file->bytes = ToriMem_Alloc(ToriMem_Net(), (size_t)size);
        assert(file->bytes);
    }
    f->piece_file = (int)(file - f->files);
    f->piece_at = at;
    f->piece_left = size - at < PIECE ? size - at : PIECE;
    return true;
}

static bool
read_pieces(
    struct FetchDat1* f,
    uint8_t const* bytes,
    int count)
{
    while( count > 0 )
    {
        struct File* const file = f->piece_file >= 0 ? &f->files[f->piece_file] : NULL;
        int const left = file ? f->piece_left : (int)sizeof(f->head) - f->head_count;
        int const taken = count < left ? count : left;

        memcpy(
            file ? (uint8_t*)file->bytes + f->piece_at : f->head + f->head_count,
            bytes,
            (size_t)taken);
        bytes += taken;
        count -= taken;
        if( !file )
        {
            f->head_count += taken;
            if( f->head_count == (int)sizeof(f->head) && !begin_piece(f) )
                return false;
            continue;
        }
        f->piece_at += taken;
        f->piece_left -= taken;
        file->got += taken;
        if( f->piece_left > 0 )
            continue;
        f->piece_file = -1;
        if( file->got >= file->size )
            file->state = FILE_HERE;
    }
    return true;
}

static bool
is_error(int count)
{
    return count < 0 && count != SOCKSTREAM_ERROR_NODATA && count != SOCKSTREAM_ERROR_WOULDBLOCK;
}

static bool
receive(
    struct FetchDat1* f,
    uint64_t now)
{
    uint8_t bytes[16 * 1024];
    int count;

    while( (count = sockstream_recv(f->stream, bytes, sizeof(bytes))) > 0 )
    {
        int const greeting = count < f->greeting_left ? count : f->greeting_left;

        f->moved_ms = now;
        f->greeting_left -= greeting;
        if( f->link == LINK_GREETING && f->greeting_left == 0 )
            f->link = LINK_OPEN;
        if( !read_pieces(f, bytes + greeting, count - greeting) )
        {
            TORIRS_ERR("torirs4: the server sent a file that nobody asked for\n");
            return false;
        }
    }
    return !is_error(count);
}

static bool
send_out(
    struct FetchDat1* f,
    uint64_t now)
{
    int const count = f->out_count > 0 ? sockstream_send(f->stream, f->out, f->out_count) : 0;

    if( count > 0 )
    {
        f->moved_ms = now;
        f->out_count -= count;
        memmove(f->out, f->out + count, (size_t)f->out_count);
    }
    return !is_error(count);
}

static void
connect_files(
    struct FetchDat1* f,
    uint64_t now)
{
    if( now < f->again_ms )
        return;
    f->stream = sockstream_new();
    assert(f->stream);
    f->link = LINK_CONNECTING;
    f->moved_ms = now;
    sockstream_connect(f->stream, f->host, f->game_port, CONNECT_MS / 1000);
}

static void
greet(struct FetchDat1* f)
{
    int const is = sockstream_poll_connect(f->stream);

    if( is == SOCKSTREAM_CONNECT_FAILED )
        lose_link(f);
    if( is != SOCKSTREAM_CONNECT_SUCCESS )
        return;
    f->link = LINK_GREETING;
    f->greeting_left = HELLO_REPLY;
    f->out[0] = HELLO_FILES;
    f->out_count = 1;
}

/* A server that hangs up while nothing is asked of it is the usual: there is another connection
 * when there is need of one. */
static void
step_files(struct FetchDat1* f)
{
    uint64_t const now = PlatformWindow_Ticks64();
    bool const waits = count_files(f, FILE_WANTED) + count_files(f, FILE_ASKED) > 0;

    if( !f->stream && waits )
        connect_files(f, now);
    if( !f->stream )
        return;
    if( f->link == LINK_CONNECTING )
        greet(f);
    if( !f->stream || f->link == LINK_CONNECTING )
    {
        if( f->stream && now - f->moved_ms > CONNECT_MS )
            lose_link(f);
        return;
    }
    if( f->link == LINK_OPEN )
        ask_for_files(f);
    if( !waits )
        f->moved_ms = now;
    if( !send_out(f, now) || !receive(f, now) || now - f->moved_ms > SILENT_MS )
    {
        lose_link(f);
        if( !waits )
            f->again_ms = 0;
    }
}

void
FetchDat1_PumpDownload(struct FetchDat1* f)
{
    assert(f);
    step_sums(f);
    for( int i = 1; i < ARCHIVES && f->sums_known && !f->sums.wanted; i++ )
        step_archive(f, i);
    step_files(f);
}

/* ---- the answers ---- */

/* As v3's disk hands it over. NULL: the server has it not. */
static void
set_answer(
    struct ToriRS_IOItem* item,
    struct RSCache_Dat1DiskArchive* archive)
{
    item->error_code = archive ? 0 : -1;
    item->data = archive;
    item->data_size = archive ? (int)sizeof(*archive) : 0;
    item->pending = 0;
}

/* `bytes` rscache's. */
static struct RSCache_Dat1DiskArchive*
make_archive(
    int table,
    int file,
    char* bytes,
    int size,
    enum RSCache_ArchiveFormat format)
{
    struct RSCache_Dat1DiskArchive* const archive = RSCACHE_CALLOC(1, sizeof(*archive));

    assert(archive);
    archive->data = bytes;
    archive->data_size = size;
    archive->archive_id = file;
    archive->table_id = table;
    archive->format = format;
    return archive;
}

/* It is packed, and behind it are two bytes that say its version. NULL: it does not unpack. */
static struct RSCache_Dat1DiskArchive*
unpack_file(struct File const* file)
{
    struct RSCache_Dat2DiskArchive packed = { .data_size = file->size - 2 };

    if( packed.data_size <= 0 )
        return NULL;
    packed.data = ToriMem_MemdupIntoRSCache(file->bytes, (size_t)packed.data_size);
    if( !RSCache_ArchiveDecompressDat(&packed, RSCACHE_ARCHIVE_FORMAT_DAT) )
    {
        TORIRS_ERR("torirs4: file %d of table %d does not unpack\n", file->file, file->table);
        RSCACHE_FREE(packed.data);
        return NULL;
    }
    return make_archive(
        file->table, file->file, packed.data, packed.data_size, RSCACHE_ARCHIVE_FORMAT_DAT);
}

/* The sums are needed to ask for it. */
static struct Archive*
want_archive(
    struct FetchDat1* f,
    int number)
{
    f->archives[number].wanted = true;
    f->sums.wanted |= !f->sums_known;
    return &f->archives[number];
}

static bool
answer_sums(
    struct FetchDat1* f,
    struct ToriRS_IOItem* item)
{
    if( !f->sums_asked )
    {
        f->sums_asked = f->sums.wanted = true;
        f->sums.again_ms = 0;
    }
    if( f->sums.wanted )
        return false;
    f->sums_asked = false;
    set_answer(
        item,
        make_archive(
            RSCACHE_DAT1_DISK_TABLE_CONFIGS,
            0,
            ToriMem_MemdupIntoRSCache(f->sums.bytes, SUMS * 4),
            SUMS * 4,
            RSCACHE_ARCHIVE_FORMAT_DAT_MULTIFILE));
    return true;
}

/* They are kept: each is read once or twice. */
static bool
answer_archive(
    struct FetchDat1* f,
    struct ToriRS_IOItem* item,
    int number)
{
    struct Archive* a;

    if( number <= 0 || number >= ARCHIVES )
    {
        set_answer(item, NULL);
        return true;
    }
    a = want_archive(f, number);
    if( a->here && f->models_in_archive && number == RSCACHE_DAT1_CONFIG_VERSION_LIST )
        set_answer(item, f->models ? PlatformXIOJag_VersionList(f->models) : NULL);
    else if( a->here )
        set_answer(
            item,
            make_archive(
                RSCACHE_DAT1_DISK_TABLE_CONFIGS,
                number,
                ToriMem_MemdupIntoRSCache(a->bytes, (size_t)a->size),
                a->size,
                RSCACHE_ARCHIVE_FORMAT_DAT_MULTIFILE));
    else if( a->missing && !f->sums.wanted )
        set_answer(item, NULL);
    else
        return false;
    return true;
}

static bool
answer_file(
    struct FetchDat1* f,
    struct ToriRS_IOItem* item,
    int table,
    int number)
{
    struct File* const file = find_file(f, table, number);

    if( !file )
        want_file(f, table, number);
    if( !file || file->state == FILE_WANTED || file->state == FILE_ASKED )
        return false;
    set_answer(item, file->state == FILE_HERE ? unpack_file(file) : NULL);
    drop_file(f, file);
    return true;
}

/* -1: the server has none. */
static int
file_of_map(
    struct FetchDat1 const* f,
    int square,
    bool locs)
{
    for( int i = 0; f->maps && i < f->maps->squares_count; i++ )
        if( f->maps->squares[i].map_id == square )
            return locs ? f->maps->squares[i].loc_archive_id
                        : f->maps->squares[i].terrain_archive_id;
    return -1;
}

/* Of 225. */
static bool
answer_from_models(
    struct FetchDat1* f,
    struct ToriRS_IOItem* item,
    int table,
    int number)
{
    struct Archive const* const a = want_archive(f, RSCACHE_DAT1_CONFIG_VERSION_LIST);

    if( !a->here && !a->missing )
        return false;
    if( f->models && table == RSCACHE_DAT1_DISK_TABLE_MODELS )
        set_answer(item, PlatformXIOJag_Model(f->models, number));
    else if( f->models && table == RSCACHE_DAT1_DISK_TABLE_ANIMATIONS )
        set_answer(item, PlatformXIOJag_AnimBase(f->models, number));
    else
        set_answer(item, NULL);
    return true;
}

bool
FetchDat1_AnswerItem(
    struct FetchDat1* f,
    struct ToriRS_IOItem* item)
{
    int const how = item->u.cache.flags;
    int const table = item->u.cache.table_id;
    int number = item->u.cache.archive_id;

    assert(f);
    if( table == RSCACHE_DAT1_DISK_TABLE_CONFIGS )
        return number == 0 ? answer_sums(f, item) : answer_archive(f, item, number);
    if( f->models_in_archive )
        return answer_from_models(f, item, table, number);
    if( how == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN || how == TORIRS_IO_CACHE_DAT1_MAP_SCENERY )
    {
        /* Which file it is, the version list says. */
        if( !f->maps && !want_archive(f, RSCACHE_DAT1_CONFIG_VERSION_LIST)->missing )
            return false;
        number = file_of_map(f, number, how == TORIRS_IO_CACHE_DAT1_MAP_SCENERY);
    }
    if( number >= 0 && number <= 0xffff && table <= RSCACHE_DAT1_DISK_TABLE_MAPS )
        return answer_file(f, item, table, number);
    set_answer(item, NULL);
    return true;
}
