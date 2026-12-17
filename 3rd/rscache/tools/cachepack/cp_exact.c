/*
 * pack(unpack(cache)) == cache. See cp_exact.h.
 */
#include "cp_exact.h"
#include "cp_revconfig.h"
#include "cp_organize.h"

#include "cp_assets.h"
#include "cp_prevbuild.h"
#include "tool_posix_compat.h"

#include "archive.h"
#include "checksum.h"
#include "compression.h"
#include "container_exact.h"
#include "dat2disk.h"
#include "dat2overlay.h"
#include "reference_table.h"
#include "xtea_config.h"
#include "../../../xteas/xteas.h"
#include "rscache_nameids.h"

#include <assert.h>
#include <pthread.h>
#ifdef _WIN32
#include <windows.h>
/* system() answers the command's exit code itself. */
#define WIFEXITED(status) 1
#define WEXITSTATUS(status) (status)
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define CP_EXACT_TABLES 255
#define CP_EXACT_MASTER 255
#define SECTOR 520

/* What a memo of a generation (the development store's partial build) holds in
 * place of the dat2's size: the generation's number with the top bit set. */
#define EXACT_MEMO_GENERATION ((uint64_t)1 << 63)

/* ------------------------------------------------------------------------ */
/* 64-bit seeks: a dat2 grows past 2 GB, and `long` is 32 bits on Windows.   */
/* ------------------------------------------------------------------------ */

static int
seek64(
    FILE* f,
    uint64_t offset)
{
#if defined(_WIN32)
    return _fseeki64(f, (__int64)offset, SEEK_SET);
#else
    return fseeko(f, (off_t)offset, SEEK_SET);
#endif
}

static uint64_t
size64(FILE* f)
{
#if defined(_WIN32)
    _fseeki64(f, 0, SEEK_END);
    return (uint64_t)_ftelli64(f);
#else
    fseeko(f, 0, SEEK_END);
    return (uint64_t)ftello(f);
#endif
}

/* ------------------------------------------------------------------------ */
/* A raw dat2 reader and a compact writer, on their own FILE handles: the    */
/* library's write path caches one handle per directory, and this pass reads */
/* one cache while writing another in the same directory.                    */
/* ------------------------------------------------------------------------ */

struct cp_raw
{
    /* The dat2 mapped whole, read-only (`map`, `map_size`); each idx file
     * read whole into `idx` (malloc'd). A group read was a seek and a 520-byte
     * fread per sector through stdio, each a system call once the seek dropped
     * the stream's buffer: a following build reads ~500,000 sectors from the
     * previous cache and as many from its own packed one (2026-12-14). */
    const uint8_t* map;
    uint64_t map_size;
#ifdef _WIN32
    HANDLE map_file;
    HANDLE map_view;
#endif
    uint8_t* idx[256];
    uint64_t idx_size[256];
    /* A generation of the development store (dat2overlay.h) has no dat2 to
     * map: its groups are read through the dat2 reader instead, and `map`
     * and `idx` stay empty. */
    struct RSCache_Dat2Disk* disk;
};

static void
raw_close(struct cp_raw* r)
{
#ifdef _WIN32
    if( r->map )
        UnmapViewOfFile(r->map);
    if( r->map_view )
        CloseHandle(r->map_view);
    if( r->map_file && r->map_file != INVALID_HANDLE_VALUE )
        CloseHandle(r->map_file);
#else
    if( r->map )
        munmap((void*)r->map, (size_t)r->map_size);
#endif
    for( int t = 0; t < 256; t++ )
        free(r->idx[t]);
    RSCache_Dat2DiskFree(r->disk);
    memset(r, 0, sizeof(*r));
}

/* `path` mapped read-only into r->map. 1 when it is (an empty file maps as
 * size 0 and no view). Opened through fopen first, so the tracking wrappers
 * see the read as they saw it before. */
static int
raw_map(
    struct cp_raw* r,
    const char* path)
{
    FILE* probe = fopen(path, "rb");
    uint64_t size;

    if( !probe )
        return 0;
    size = size64(probe);
    fclose(probe);
    r->map_size = size;
    if( size == 0 )
        return 1;
#ifdef _WIN32
    r->map_file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if( r->map_file == INVALID_HANDLE_VALUE )
        return 0;
    r->map_view = CreateFileMappingA(r->map_file, NULL, PAGE_READONLY, 0, 0, NULL);
    if( !r->map_view )
        return 0;
    r->map = MapViewOfFile(r->map_view, FILE_MAP_READ, 0, 0, 0);
    return r->map != NULL;
#else
    {
        int fd = open(path, O_RDONLY);
        void* at;

        if( fd < 0 )
            return 0;
        at = mmap(NULL, (size_t)size, PROT_READ, MAP_SHARED, fd, 0);
        close(fd);
        if( at == MAP_FAILED )
            return 0;
        r->map = at;
        return 1;
    }
#endif
}

static int
raw_open(
    struct cp_raw* r,
    const char* dir)
{
    char path[1400];

    memset(r, 0, sizeof(*r));
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    {
        FILE* probe = fopen(path, "rb");

        if( probe )
            fclose(probe);
        else if( RSCache_Dat2OverlayPresent(dir) )
        {
            r->disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
            return r->disk != NULL;
        }
    }
    if( !raw_map(r, path) )
    {
        raw_close(r);
        return 0;
    }
    for( int t = 0; t < 256; t++ )
    {
        FILE* f;

        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, t);
        f = fopen(path, "rb");
        if( !f )
            continue;
        r->idx_size[t] = size64(f);
        r->idx[t] = malloc(r->idx_size[t] ? (size_t)r->idx_size[t] : 1);
        assert(r->idx[t]);
        if( seek64(f, 0) != 0 ||
            fread(r->idx[t], 1, (size_t)r->idx_size[t], f) != (size_t)r->idx_size[t] )
        {
            fclose(f);
            raw_close(r);
            return 0;
        }
        fclose(f);
    }
    return 1;
}

static uint8_t* raw_read(struct cp_raw* r, int table, int group, uint32_t* out_size);

int
cp_exact_stored_crcs(
    const char* dir,
    int table,
    uint32_t* crcs,
    uint8_t* present,
    int capacity)
{
    struct cp_raw r;
    int count;

    assert(dir);
    assert(crcs);
    assert(present);
    assert(table >= 0);
    assert(table < 256);
    if( !raw_open(&r, dir) )
        return -1;
    count = r.disk ? capacity : (int)(r.idx_size[table] / 6u);
    if( count > capacity )
        count = capacity;
    for( int g = 0; g < count; g++ )
    {
        uint32_t size = 0;
        uint8_t* bytes = raw_read(&r, table, g, &size);

        present[g] = bytes != NULL;
        crcs[g] = bytes ? (uint32_t)RSCache_Crc32Buffer(bytes, (int)size) : 0;
        free(bytes);
    }
    raw_close(&r);
    return count;
}

/** The group's stored bytes, or NULL when the index has no entry for it. A
 *  broken sector chain is also NULL, with a line saying where it broke. */
static uint8_t*
raw_read(
    struct cp_raw* r,
    int table,
    int group,
    uint32_t* out_size)
{
    uint8_t entry[6];
    uint8_t sector_bytes[SECTOR];

    assert(out_size);
    *out_size = 0;
    if( r->disk )
    {
        uint8_t* data = NULL;
        int size = 0;

        if( r->disk->store.get(r->disk->store.user, table, group, &data, &size) != 1 )
            return NULL;
        *out_size = (uint32_t)size;
        return data;
    }
    if( !r->idx[table] || (uint64_t)(group + 1) * 6u > r->idx_size[table] )
        return NULL;
    memcpy(entry, r->idx[table] + (uint64_t)group * 6u, 6);
    uint32_t size = ((uint32_t)entry[0] << 16) | ((uint32_t)entry[1] << 8) | entry[2];
    uint32_t sector = ((uint32_t)entry[3] << 16) | ((uint32_t)entry[4] << 8) | entry[5];
    if( sector == 0 )
        return NULL;

    uint8_t* out = malloc(size ? size : 1);
    assert(out);
    int wide = group > 0xffff;
    uint32_t header = wide ? 10u : 8u;
    uint32_t got = 0;
    int part = 0;
    while( got < size )
    {
        uint64_t at = (uint64_t)sector * SECTOR;
        uint64_t left = at < r->map_size ? r->map_size - at : 0;

        if( sector == 0 || left < header )
        {
            fprintf(stderr, "cachepack: idx%d group %d: sector chain ends early\n", table, group);
            free(out);
            return NULL;
        }
        memcpy(sector_bytes, r->map + at, left < SECTOR ? (size_t)left : SECTOR);
        const uint8_t* h = sector_bytes;
        int h_group, h_part, h_table;
        uint32_t next;
        if( wide )
        {
            h_group = (int)(((uint32_t)h[0] << 24) | ((uint32_t)h[1] << 16) | ((uint32_t)h[2] << 8) | h[3]);
            h_part = (h[4] << 8) | h[5];
            next = ((uint32_t)h[6] << 16) | ((uint32_t)h[7] << 8) | h[8];
            h_table = h[9];
        }
        else
        {
            h_group = (h[0] << 8) | h[1];
            h_part = (h[2] << 8) | h[3];
            next = ((uint32_t)h[4] << 16) | ((uint32_t)h[5] << 8) | h[6];
            h_table = h[7];
        }
        if( h_group != group || h_part != (part & 0xffff) || h_table != table )
        {
            fprintf(stderr, "cachepack: idx%d group %d: sector %u belongs to idx%d group %d\n",
                    table, group, sector, h_table, h_group);
            free(out);
            return NULL;
        }
        uint32_t n = size - got;
        if( n > SECTOR - header )
            n = SECTOR - header;
        if( header + n > left )
        {
            fprintf(stderr, "cachepack: idx%d group %d: sector chain ends early\n", table, group);
            free(out);
            return NULL;
        }
        memcpy(out + got, sector_bytes + header, n);
        got += n;
        part++;
        sector = next;
    }
    *out_size = size;
    return out;
}

struct cp_rawout
{
    FILE* dat;
    FILE* idx[256];
    /* Each idx file's length and stream position: this writer made the file
     * and is its only writer, so a group after the last one is a plain write
     * (a seek on a stream open for update is a syscall and drops its buffer;
     * 121,669 groups made two each). */
    uint64_t idx_end[256];
    uint64_t idx_pos[256];
    uint64_t sectors;
    char dir[1200];
};

static int
rawout_open(
    struct cp_rawout* w,
    const char* dir)
{
    char path[1400];
    uint8_t zero[SECTOR] = { 0 };

    memset(w, 0, sizeof(*w));
    snprintf(w->dir, sizeof(w->dir), "%s", dir);
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    w->dat = fopen(path, "wb");
    if( !w->dat )
        return 0;
    /* A sector is 520 bytes: through stdio's 4 KB buffer the whole cache was
     * ~80,000 writes (2026-12-14). */
    setvbuf(w->dat, NULL, _IOFBF, 1 << 20);
    /* Sector 0 is "absent" to every index reader. */
    if( fwrite(zero, 1, SECTOR, w->dat) != SECTOR )
        return 0;
    w->sectors = 1;
    return 1;
}

static int
rawout_put(
    struct cp_rawout* w,
    int table,
    int group,
    const uint8_t* data,
    uint32_t size)
{
    uint8_t s[SECTOR];
    int wide = group > 0xffff;
    uint32_t header = wide ? 10u : 8u;
    uint32_t first = (uint32_t)w->sectors;
    uint32_t done = 0;
    int part = 0;

    assert(table >= 0 && table < 256);
    assert(data || size == 0);
    assert(size < (1u << 24));
    if( !w->idx[table] )
    {
        char path[1400];
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", w->dir, table);
        w->idx[table] = fopen(path, "w+b");
        if( !w->idx[table] )
            return 0;
    }

    do
    {
        uint32_t n = size - done;
        if( n > SECTOR - header )
            n = SECTOR - header;
        uint32_t next = done + n < size ? (uint32_t)w->sectors + 1u : 0u;
        memset(s, 0, sizeof(s));
        if( wide )
        {
            s[0] = (uint8_t)(group >> 24);
            s[1] = (uint8_t)(group >> 16);
            s[2] = (uint8_t)(group >> 8);
            s[3] = (uint8_t)group;
            s[4] = (uint8_t)(part >> 8);
            s[5] = (uint8_t)part;
            s[6] = (uint8_t)(next >> 16);
            s[7] = (uint8_t)(next >> 8);
            s[8] = (uint8_t)next;
            s[9] = (uint8_t)table;
        }
        else
        {
            s[0] = (uint8_t)(group >> 8);
            s[1] = (uint8_t)group;
            s[2] = (uint8_t)(part >> 8);
            s[3] = (uint8_t)part;
            s[4] = (uint8_t)(next >> 16);
            s[5] = (uint8_t)(next >> 8);
            s[6] = (uint8_t)next;
            s[7] = (uint8_t)table;
        }
        if( n )
            memcpy(s + header, data + done, n);
        if( fwrite(s, 1, SECTOR, w->dat) != SECTOR )
            return 0;
        w->sectors++;
        done += n;
        part++;
    } while( done < size );

    uint8_t entry[6] = {
        (uint8_t)(size >> 16), (uint8_t)(size >> 8), (uint8_t)size,
        (uint8_t)(first >> 16), (uint8_t)(first >> 8), (uint8_t)first,
    };
    uint64_t at = (uint64_t)group * 6u;
    uint64_t end = w->idx_end[table];
    if( end < at )
    {
        uint8_t zeros[4096] = { 0 };
        if( w->idx_pos[table] != end && seek64(w->idx[table], end) != 0 )
            return 0;
        while( end < at )
        {
            uint64_t n = at - end > sizeof(zeros) ? sizeof(zeros) : at - end;
            if( fwrite(zeros, 1, (size_t)n, w->idx[table]) != n )
                return 0;
            end += n;
        }
        w->idx_end[table] = end;
        w->idx_pos[table] = end;
    }
    if( w->idx_pos[table] != at && seek64(w->idx[table], at) != 0 )
        return 0;
    if( fwrite(entry, 1, 6, w->idx[table]) != 6 )
        return 0;
    w->idx_pos[table] = at + 6;
    if( w->idx_end[table] < at + 6 )
        w->idx_end[table] = at + 6;
    return 1;
}

static int
rawout_close(struct cp_rawout* w)
{
    int ok = 1;
    if( w->dat && fclose(w->dat) != 0 )
        ok = 0;
    for( int t = 0; t < 256; t++ )
        if( w->idx[t] && fclose(w->idx[t]) != 0 )
            ok = 0;
    memset(w, 0, sizeof(*w));
    return ok;
}

/* ------------------------------------------------------------------------ */
/* Containers                                                                */
/* ------------------------------------------------------------------------ */

static uint32_t
be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/** Where the container ends and its trailer begins; 0 when `raw` is too short
 *  to be one. */
static uint32_t
container_end(
    const uint8_t* raw,
    uint32_t size)
{
    if( size < 5 )
        return 0;
    uint32_t end = (raw[0] == 0 ? 5u : 9u) + be32(raw + 1);
    return end <= size ? end : 0;
}

/**
 * The payload a container holds, decrypted with `key` first when one is
 * given. NULL when it does not decode (a wrong key, a damaged body).
 */
static uint8_t*
container_payload(
    const uint8_t* raw,
    uint32_t size,
    const int32_t* key,
    uint32_t* out_size)
{
    uint32_t end = container_end(raw, size);
    *out_size = 0;
    if( !end || raw[0] > 2 )
        return NULL;

    uint8_t* copy = malloc(end);
    assert(copy);
    memcpy(copy, raw, end);
    if( key )
    {
        int32_t k[4];
        memcpy(k, key, sizeof(k));
        xteas_decrypt((char*)copy + 5, (int)(end - 5u), k);
    }

    uint32_t body = be32(copy + 1);
    if( copy[0] == 0 )
    {
        uint8_t* out = malloc(body ? body : 1);
        assert(out);
        memcpy(out, copy + 5, body);
        free(copy);
        *out_size = body;
        return out;
    }

    uint32_t length = be32(copy + 5);
    /* A length the client would refuse; also what a wrong key reads as. */
    if( length > 64u * 1024u * 1024u )
    {
        free(copy);
        return NULL;
    }
    uint8_t* out = malloc(length ? length : 1);
    assert(out);
    uint32_t got = length;
    if( length )
    {
        if( copy[0] == 1 )
            got = RSCache_CompressionBzipDecompress(out, (int)length, copy + 9, (int)body);
        else
            got = RSCache_CompressionGzipDecompress(out, (int)length, copy + 9, (int)body, 0);
    }
    free(copy);
    if( got != length )
    {
        free(out);
        return NULL;
    }
    *out_size = length;
    return out;
}

/* ------------------------------------------------------------------------ */
/* The stated tables                                                          */
/* ------------------------------------------------------------------------ */

struct cp_exact_group
{
    int id;
    int compression;
    int version;
    int trailer; /* the 2-byte trailer after the container, or -1 for none */
    int name_hash;
    int file_count;
    int* file_name_hashes; /* file_count, under FLAG_IDENTIFIERS */
};

struct cp_exact_table
{
    int stated;
    int protocol;
    int version;
    int flags;
    int compression;
    int group_count;
    struct cp_exact_group* groups; /* ascending id */
};

static void
exact_table_free(struct cp_exact_table* t)
{
    for( int i = 0; i < t->group_count; i++ )
        free(t->groups[i].file_name_hashes);
    free(t->groups);
    memset(t, 0, sizeof(*t));
}

static const char*
compression_name(int c)
{
    switch( c )
    {
    case RSCACHE_ARCHIVE_COMPRESSION_NONE:
        return "none";
    case RSCACHE_ARCHIVE_COMPRESSION_BZIP2:
        return "bzip2";
    case RSCACHE_ARCHIVE_COMPRESSION_GZIP:
        return "gzip";
    }
    return NULL;
}

static int
compression_parse(const char* s)
{
    for( int c = 0; c <= 2; c++ )
        if( strcmp(s, compression_name(c)) == 0 )
            return c;
    return -1;
}

/* The flags a table states, spelled. FLAG_HASH (0x8) has no encoder here and
 * no OldSchool cache sets it; unpack refuses a table that does. */
static const struct
{
    int bit;
    const char* name;
} k_flags[] = {
    { RSCACHE_REFTABLE_FLAG_IDENTIFIERS, "names" },
    { RSCACHE_REFTABLE_FLAG_WHIRLPOOL, "whirlpool" },
    { RSCACHE_REFTABLE_FLAG_SIZES, "sizes" },
};

static void
flags_spell(
    int flags,
    char* out,
    size_t cap)
{
    out[0] = '\0';
    for( size_t i = 0; i < sizeof(k_flags) / sizeof(k_flags[0]); i++ )
    {
        if( !(flags & k_flags[i].bit) )
            continue;
        if( out[0] )
            strncat(out, ",", cap - strlen(out) - 1);
        strncat(out, k_flags[i].name, cap - strlen(out) - 1);
    }
    if( !out[0] )
        snprintf(out, cap, "none");
}

static int
flags_parse(const char* s)
{
    int flags = 0;
    if( strcmp(s, "none") == 0 )
        return 0;
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", s);
    for( char* tok = strtok(buf, ","); tok; tok = strtok(NULL, ",") )
    {
        int bit = 0;
        for( size_t i = 0; i < sizeof(k_flags) / sizeof(k_flags[0]); i++ )
            if( strcmp(tok, k_flags[i].name) == 0 )
                bit = k_flags[i].bit;
        if( !bit )
            return -1;
        flags |= bit;
    }
    return flags;
}

/**
 * The file a table's statement lives in: beside the pack file that names the
 * same index's groups. Configs are `2_configs`, every asset table is its
 * pack's stem, and an index with neither (gamevals) is `<id>_<what>`.
 */
static void
exact_path(
    const struct CP_Ctx* ctx,
    struct RSCache_Dat2Disk* disk,
    int table_id,
    char* out,
    size_t cap)
{
    const char* stem = NULL;
    char fallback[64];

    if( table_id == RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_CONFIGS) )
        stem = "2_configs";
    for( int a = 0; !stem && a < CP_ASSET_COUNT; a++ )
    {
        if( RSCache_Dat2DiskTableId(disk, cp_asset(a)->table) == table_id )
            stem = cp_asset(a)->pack;
    }
    if( !stem )
    {
        if( table_id == RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_GAMEVALS) )
            snprintf(fallback, sizeof(fallback), "%d_gamevals", table_id);
        else
            snprintf(fallback, sizeof(fallback), "%d_table", table_id);
        stem = fallback;
    }
    {
        char file[96];
        snprintf(file, sizeof(file), "%s.groups", stem);
        cp_state_path(ctx, file, out, cap);
    }
}

/* "key=value" out of a space-separated line; NULL when absent. Writes the
 * value, NUL-terminated, into `out`. */
static const char*
line_value(
    const char* line,
    const char* key,
    char* out,
    size_t cap)
{
    size_t klen = strlen(key);
    const char* p = line;
    while( *p )
    {
        while( *p == ' ' || *p == '\t' )
            p++;
        if( strncmp(p, key, klen) == 0 && p[klen] == '=' )
        {
            const char* v = p + klen + 1;
            size_t n = strcspn(v, " \t\r\n");
            if( n >= cap )
                n = cap - 1;
            memcpy(out, v, n);
            out[n] = '\0';
            return out;
        }
        p += strcspn(p, " \t\r\n");
        while( *p == '\r' || *p == '\n' )
            p++;
    }
    return NULL;
}

static int
parse_int(
    const char* s,
    int* out)
{
    char* end;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if( errno || end == s || *end || v < INT32_MIN || v > (long long)UINT32_MAX )
        return 0;
    *out = (int)(int32_t)(uint32_t)(v & 0xffffffffLL);
    return 1;
}

static int
grow_line(
    char** buf,
    size_t* cap,
    FILE* f)
{
    size_t n = 0;
    int c;
    while( (c = fgetc(f)) != EOF )
    {
        if( n + 2 > *cap )
        {
            *cap = *cap ? *cap * 2 : 256;
            *buf = realloc(*buf, *cap);
            assert(*buf);
        }
        if( c == '\n' )
            break;
        (*buf)[n++] = (char)c;
    }
    if( n == 0 && c == EOF )
        return 0;
    if( !*buf )
    {
        *cap = 16;
        *buf = malloc(*cap);
        assert(*buf);
    }
    (*buf)[n] = '\0';
    return 1;
}

/**
 * Read one .groups file. 1: read (t->stated set); 0: no such file; -1: the file
 * is wrong, with a line saying where.
 */
static int
exact_table_load(
    const char* path,
    struct cp_exact_table* t)
{
    memset(t, 0, sizeof(*t));
    FILE* f = fopen(path, "rb");
    if( !f )
        return 0;

    char* line = NULL;
    size_t cap = 0;
    int lineno = 0;
    int have_protocol = 0, have_version = 0, have_flags = 0, have_compression = 0;
    int group_cap = 0;
    int ok = 1;
    char v[256];

    while( ok && grow_line(&line, &cap, f) )
    {
        lineno++;
        char* p = line;
        while( *p == ' ' || *p == '\t' )
            p++;
        if( !*p || *p == '\r' || (p[0] == '/' && p[1] == '/') || *p == '#' )
            continue;

        if( strncmp(p, "group=", 6) == 0 )
        {
            if( !(have_protocol && have_version && have_flags && have_compression) )
            {
                fprintf(stderr, "%s:%d: a group before protocol=, version=, flags= and compression=\n",
                        path, lineno);
                ok = 0;
                break;
            }
            if( t->group_count == group_cap )
            {
                group_cap = group_cap ? group_cap * 2 : 256;
                t->groups = realloc(t->groups, (size_t)group_cap * sizeof(*t->groups));
                assert(t->groups);
            }
            struct cp_exact_group* g = &t->groups[t->group_count];
            memset(g, 0, sizeof(*g));
            if( !line_value(p, "group", v, sizeof(v)) || !parse_int(v, &g->id) || g->id < 0 ||
                (t->group_count && g->id <= t->groups[t->group_count - 1].id) )
            {
                fprintf(stderr, "%s:%d: group= must be a group id, ascending\n", path, lineno);
                ok = 0;
                break;
            }
            if( !line_value(p, "compression", v, sizeof(v)) ||
                (g->compression = compression_parse(v)) < 0 )
            {
                fprintf(stderr, "%s:%d: compression= must be none, bzip2 or gzip\n", path, lineno);
                ok = 0;
                break;
            }
            if( !line_value(p, "version", v, sizeof(v)) || !parse_int(v, &g->version) )
            {
                fprintf(stderr, "%s:%d: version= is missing or not a number\n", path, lineno);
                ok = 0;
                break;
            }
            if( !line_value(p, "trailer", v, sizeof(v)) ||
                !(strcmp(v, "none") == 0 ? (g->trailer = -1, 1)
                                         : parse_int(v, &g->trailer) && g->trailer >= 0 &&
                                               g->trailer <= 0xffff) )
            {
                fprintf(stderr, "%s:%d: trailer= must be none or a number 0..65535\n", path,
                        lineno);
                ok = 0;
                break;
            }
            if( t->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS )
            {
                if( !line_value(p, "name_hash", v, sizeof(v)) || !parse_int(v, &g->name_hash) )
                {
                    fprintf(stderr, "%s:%d: a table with names states name_hash= on every group\n",
                            path, lineno);
                    ok = 0;
                    break;
                }
                char* list = malloc(cap + 1);
                assert(list);
                if( !line_value(p, "file_name_hashes", list, cap + 1) )
                {
                    fprintf(stderr, "%s:%d: a table with names states file_name_hashes= on every "
                                    "group\n",
                            path, lineno);
                    free(list);
                    ok = 0;
                    break;
                }
                int n = 1;
                for( char* c = list; *c; c++ )
                    n += *c == ',';
                g->file_name_hashes = malloc((size_t)n * sizeof(int));
                assert(g->file_name_hashes);
                g->file_count = 0;
                for( char* tok = strtok(list, ","); tok; tok = strtok(NULL, ",") )
                {
                    if( !parse_int(tok, &g->file_name_hashes[g->file_count]) )
                    {
                        ok = 0;
                        break;
                    }
                    g->file_count++;
                }
                free(list);
                if( !ok || g->file_count != n )
                {
                    fprintf(stderr, "%s:%d: file_name_hashes= is a comma list of numbers\n", path,
                            lineno);
                    ok = 0;
                    break;
                }
            }
            t->group_count++;
            continue;
        }

        char key[64];
        size_t klen = strcspn(p, "=");
        if( !p[klen] || klen >= sizeof(key) )
        {
            fprintf(stderr, "%s:%d: not key=value\n", path, lineno);
            ok = 0;
            break;
        }
        memcpy(key, p, klen);
        key[klen] = '\0';
        if( !line_value(p, key, v, sizeof(v)) )
            v[0] = '\0';
        if( strcmp(key, "protocol") == 0 && parse_int(v, &t->protocol) )
            have_protocol = 1;
        else if( strcmp(key, "version") == 0 && parse_int(v, &t->version) )
            have_version = 1;
        else if( strcmp(key, "flags") == 0 && (t->flags = flags_parse(v)) >= 0 )
            have_flags = 1;
        else if( strcmp(key, "compression") == 0 && (t->compression = compression_parse(v)) >= 0 )
            have_compression = 1;
        else
        {
            fprintf(stderr, "%s:%d: unknown or malformed `%s`\n", path, lineno, key);
            ok = 0;
        }
    }
    free(line);
    fclose(f);
    if( ok && !(have_protocol && have_version && have_flags && have_compression) )
    {
        fprintf(stderr, "%s: protocol=, version=, flags= and compression= are each required\n",
                path);
        ok = 0;
    }
    if( ok && (t->protocol < 5 || t->protocol > 7) )
    {
        fprintf(stderr, "%s: protocol=%d; a reference table is protocol 5, 6 or 7\n", path,
                t->protocol);
        ok = 0;
    }
    if( !ok )
    {
        exact_table_free(t);
        return -1;
    }
    t->stated = 1;
    return 1;
}

static const struct cp_exact_group*
exact_find(
    const struct cp_exact_table* t,
    int id)
{
    int lo = 0, hi = t->group_count - 1;
    while( lo <= hi )
    {
        int mid = (lo + hi) / 2;
        if( t->groups[mid].id == id )
            return &t->groups[mid];
        if( t->groups[mid].id < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* ------------------------------------------------------------------------ */
/* unpack                                                                     */
/* ------------------------------------------------------------------------ */

static const char k_preamble[] =
    "// The reference table of this cache index and the container of every group in it,\n"
    "// as the cache this tree was unpacked from stored them. Nothing here can be\n"
    "// derived from the payloads: Jagex's packer did not choose the smallest\n"
    "// compression, and a version is a history. `cachepack pack` re-states every group\n"
    "// from this file, compressing it the way Jagex's packer does, so an unedited tree\n"
    "// packs back to that cache byte for byte (`cachepack exact` checks it).\n"
    "//\n"
    "//   protocol=     the reference table's format (5, 6 or 7)\n"
    "//   version=      the table's own version (protocol 6 and up carry it)\n"
    "//   flags=        what the table carries per group: names, whirlpool, sizes (or none)\n"
    "//   compression=  the table's own container\n"
    "//   group=<id> compression=<none|bzip2|gzip> version=<n> trailer=<none|n>\n"
    "//                [name_hash=<n> file_name_hashes=<n,...>]   (when flags has names)\n"
    "//\n"
    "// trailer= is the 2 bytes stored after the container (Jagex's packer writes the\n"
    "// version's low 16 bits there; an edited cache may store none).\n"
    "//\n"
    "// The CRC, the sizes, the whirlpool digest and the file ids are not here: they\n"
    "// are read from what is packed. name_hash is the table's, whatever the pack file\n"
    "// calls the group. A group this file does not list is new; it keeps what its\n"
    "// writer gave it.\n"
    "\n";

static int
mkdir_one(const char* path)
{
#if defined(_WIN32)
    return _mkdir(path) == 0 || errno == EEXIST;
#else
    return mkdir(path, 0777) == 0 || errno == EEXIST;
#endif
}

/* An empty directory, removed. msvcrt's remove() does not remove
 * directories, and every Windows build left an empty exact.tmp beside its
 * client cache. */
static void
rmdir_one(const char* path)
{
#if defined(_WIN32)
    _rmdir(path);
#else
    rmdir(path);
#endif
}

int
cp_state_dir_make(const struct CP_Ctx* ctx)
{
    char path[1200];

    assert(ctx);
    cp_state_path(ctx, "", path, sizeof(path));
    for( char* p = path + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
        mkdir_one(path);
        *p = '/';
    }
    return mkdir_one(path);
}

int
cp_exact_export(struct CP_Ctx* ctx)
{
    assert(ctx);
    assert(ctx->cache_open);
    struct RSCache_Dat2Disk* disk = ctx->cache.disk;
    struct cp_raw raw;
    char dir[1200];

    if( !raw_open(&raw, ctx->cache_dir) )
    {
        fprintf(stderr, "cachepack: cannot read %s/main_file_cache.dat2\n", ctx->cache_dir);
        return 0;
    }
    (void)dir;
    if( !cp_state_dir_make(ctx) )
    {
        fprintf(stderr, "cachepack: cannot create the revision's statement folder\n");
        raw_close(&raw);
        return 0;
    }

    int ok = 1;
    int tables = 0;
    int unstated_count = 0;
    long groups = 0;
    for( int t = 0; ok && t < CP_EXACT_TABLES; t++ )
    {
        uint32_t table_size = 0;
        uint8_t* table_raw = raw_read(&raw, CP_EXACT_MASTER, t, &table_size);
        if( !table_raw )
            continue;

        uint32_t end = container_end(table_raw, table_size);
        uint32_t payload_size = 0;
        uint8_t* payload = container_payload(table_raw, table_size, NULL, &payload_size);
        if( !end || !payload )
        {
            fprintf(stderr, "cachepack: idx255 group %d does not decode\n", t);
            free(table_raw);
            ok = 0;
            break;
        }
        /* A table this cannot state exactly is not stated: pack then writes it
         * as the library does, and `cachepack exact` reports it as differing. */
        const char* unstated = NULL;
        char why[160];
        if( end != table_size )
        {
            snprintf(why, sizeof(why), "its reference table has a %u-byte trailer and pack writes "
                                       "none", table_size - end);
            unstated = why;
        }
        int table_compression = table_raw[0];
        free(table_raw);

        /* The library's encoder has to give these bytes back, or nothing
         * written below can: checked here, where the cache is still at hand. */
        struct RSCache_ReferenceTable* rt =
            RSCache_ReferenceTableNewDecode((char*)payload, (int)payload_size);
        if( !rt )
        {
            fprintf(stderr, "cachepack: the reference table of idx%d does not decode\n", t);
            ok = 0;
        }
        if( ok && !unstated )
        {
            uint32_t bound = RSCache_ReferenceTableEncodeBound(rt);
            uint8_t* again = malloc(bound ? bound : 1);
            assert(again);
            uint32_t again_size = RSCache_ReferenceTableEncode(rt, again, bound);
            if( again_size != payload_size || memcmp(again, payload, payload_size) != 0 )
            {
                snprintf(why, sizeof(why), "its reference table does not encode back to its own "
                                           "bytes (%u of %u)", again_size, payload_size);
                unstated = why;
            }
            free(again);
            if( !unstated && (rt->flags & ~(RSCACHE_REFTABLE_FLAG_IDENTIFIERS |
                                            RSCACHE_REFTABLE_FLAG_WHIRLPOOL |
                                            RSCACHE_REFTABLE_FLAG_SIZES)) )
            {
                snprintf(why, sizeof(why), "its reference table sets flags 0x%x; only names, "
                                           "whirlpool and sizes have a writer", rt->flags);
                unstated = why;
            }
        }
        /* Every group must be a container with no trailer or a 2-byte one. */
        for( int i = 0; ok && !unstated && i < rt->id_count; i++ )
        {
            uint32_t size = 0;
            uint8_t* group = raw_read(&raw, t, rt->ids[i], &size);
            uint32_t gend = group ? container_end(group, size) : 0;
            if( !group || !gend || group[0] > 2 || (size - gend != 0 && size - gend != 2) )
            {
                snprintf(why, sizeof(why), "group %d is %s", rt->ids[i],
                         !group ? "listed and not stored" : "not a container with a 0 or 2-byte trailer");
                unstated = why;
            }
            free(group);
        }
        free(payload);
        if( !ok )
        {
            if( rt )
                RSCache_ReferenceTableFree(rt);
            break;
        }

        char path[1400];
        exact_path(ctx, disk, t, path, sizeof(path));
        if( unstated )
        {
            printf("cachepack: idx%d is not stated exactly: %s\n", t, unstated);
            remove(path); /* a re-unpack over an older tree */
            RSCache_ReferenceTableFree(rt);
            unstated_count++;
            continue;
        }
        FILE* f = fopen(path, "wb");
        if( !f )
        {
            fprintf(stderr, "cachepack: cannot write %s\n", path);
            RSCache_ReferenceTableFree(rt);
            ok = 0;
            break;
        }
        char flags[64];
        flags_spell(rt->flags, flags, sizeof(flags));
        fputs(k_preamble, f);
        fprintf(f, "protocol=%d\nversion=%d\nflags=%s\ncompression=%s\n\n", rt->format,
                rt->format >= 6 ? rt->version : 0, flags, compression_name(table_compression));

        for( int i = 0; ok && i < rt->id_count; i++ )
        {
            int id = rt->ids[i];
            uint32_t size = 0;
            uint8_t* group = raw_read(&raw, t, id, &size);
            if( !group )
            {
                fprintf(stderr, "cachepack: idx%d group %d is listed and not stored; pack could "
                                "not reproduce the table\n",
                        t, id);
                ok = 0;
                break;
            }
            uint32_t gend = container_end(group, size);
            int version = RSCache_ReferenceTableVersion(rt, id);
            fprintf(f, "group=%d compression=%s version=%d", id, compression_name(group[0]),
                    version);
            if( size - gend == 2 )
                fprintf(f, " trailer=%d", (group[gend] << 8) | group[gend + 1]);
            else
                fprintf(f, " trailer=none");
            free(group);
            if( rt->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS )
            {
                fprintf(f, " name_hash=%d file_name_hashes=", RSCache_ReferenceTableIdentifier(rt, id));
                int n = RSCache_ReferenceTableChildCount(rt, id);
                for( int j = 0; j < n; j++ )
                    fprintf(f, "%s%d", j ? "," : "", RSCache_ReferenceTableChildNameHash(rt, id, j));
            }
            fputc('\n', f);
            groups++;
        }
        if( fclose(f) != 0 )
            ok = 0;
        RSCache_ReferenceTableFree(rt);
        tables++;
    }
    raw_close(&raw);
    if( ok )
        printf("Stated %d reference table(s) and %ld group container(s) in pack/*.groups%s\n",
               tables, groups, unstated_count ? "; the rest are not stated (above)" : "");
    return ok;
}

static int
copy_file(
    const char* from,
    const char* to)
{
    FILE* in = fopen(from, "rb");
    if( !in )
        return 0;
    FILE* out = fopen(to, "wb");
    if( !out )
    {
        fclose(in);
        return 0;
    }
    char buf[65536];
    size_t n;
    int ok = 1;
    while( (n = fread(buf, 1, sizeof(buf), in)) > 0 )
        if( fwrite(buf, 1, n, out) != n )
            ok = 0;
    fclose(in);
    if( fclose(out) != 0 )
        ok = 0;
    return ok;
}

static void
keys_path(
    const struct CP_Ctx* ctx,
    char* out,
    size_t cap)
{
    char file[96];

    if( ctx->keys_file[0] )
    {
        snprintf(out, cap, "%s", ctx->keys_file);
        return;
    }
    snprintf(file, sizeof(file), "%s.xteas.json", cp_asset(CP_ASSET_MAP)->pack);
    cp_state_path(ctx, file, out, cap);
}

int
cp_exact_keys_unpack(struct CP_Ctx* ctx)
{
    char from[1200], to[1200], dir[1200];

    assert(ctx);
    snprintf(from, sizeof(from), "%s/xteas.json", ctx->cache_dir);
    FILE* probe = fopen(from, "rb");
    if( !probe )
        return 1;
    fclose(probe);

    int count = RSCache_XteaConfigLoadKeys(from);
    if( count < 0 )
    {
        fprintf(stderr, "cachepack: %s is not a key list\n", from);
        return 0;
    }
    (void)dir;
    if( !cp_state_dir_make(ctx) )
    {
        fprintf(stderr, "cachepack: cannot create the revision's statement folder\n");
        return 0;
    }
    keys_path(ctx, to, sizeof(to));
    if( !copy_file(from, to) )
    {
        fprintf(stderr, "cachepack: cannot write %s\n", to);
        return 0;
    }
    printf("Loaded %d map key(s) from %s; the revision carries them as %s\n", count, from, to);
    return 1;
}

int
cp_exact_keys_pack(struct CP_Ctx* ctx)
{
    char path[1200];

    assert(ctx);
    keys_path(ctx, path, sizeof(path));
    FILE* probe = fopen(path, "rb");
    if( !probe )
    {
        /* Stated by name, it must be there; the default is there or not. */
        if( ctx->keys_file[0] )
            fprintf(stderr, "cachepack: %s: the stated map key file is missing\n", path);
        return !ctx->keys_file[0];
    }
    fclose(probe);
    int count = RSCache_XteaConfigLoadKeys(path);
    if( count < 0 )
    {
        fprintf(stderr, "cachepack: %s is not a key list\n", path);
        return 0;
    }
    printf("Loaded %d map key(s) from %s\n", count, path);
    return 1;
}

int
cp_exact_tree_states(const struct CP_Ctx* ctx)
{
    assert(ctx);
    if( !ctx->cache_open )
        return 0;
    for( int t = 0; t < CP_EXACT_TABLES; t++ )
    {
        char path[1400];
        exact_path(ctx, ctx->cache.disk, t, path, sizeof(path));
        FILE* f = fopen(path, "rb");
        if( f )
        {
            fclose(f);
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------ */
/* pack: re-state the cache                                                  */
/* ------------------------------------------------------------------------ */

static int32_t*
group_key(
    int table_id,
    int maps_table,
    int group)
{
    if( table_id != maps_table )
        return NULL;
    int32_t* key = RSCache_XteaConfigFindKey(table_id, group);
    if( key && !key[0] && !key[1] && !key[2] && !key[3] )
        return NULL; /* a zero key is a square stored plain */
    return key;
}

/* ------------------------------------------------------------------------ */
/* The finish's memo (CP_Ctx.exact_memo_*): per re-stated group, what went in */
/* (the payload's two 64-bit hashes and size, compression, trailer, key), so  */
/* the next build can take this build's container for a group whose inputs    */
/* are the same instead of compressing it again: bzip2 and exact gzip of     */
/* 121,669 groups were 20-40 % of a torirs pair build on every platform.      */
/* ------------------------------------------------------------------------ */

#define EXACT_MEMO_MAGIC "TRPXMEM1"

struct exact_memo_entry
{
    int32_t table;
    int32_t id;
    uint32_t plain_size;
    uint64_t h1;
    uint64_t h2;
    int32_t compression;
    int32_t trailer;
    int32_t keyed;
    int32_t key[4];
    /* The container this build wrote: CRC32 of its body (the reference
     * table's), so a reuse is checked against the bytes it reads back. */
    uint32_t final_crc;
};

struct exact_memo
{
    struct exact_memo_entry* entries;
    int count;
    int capacity;
    int32_t* slots; /* open addressing over (table, id): entry index + 1, 0 empty */
    uint32_t slot_mask;
    uint64_t dat2_size; /* of the cache the memo describes */
};

static void
exact_plain_hash(
    const uint8_t* p,
    uint32_t n,
    uint64_t* h1,
    uint64_t* h2)
{
    uint64_t a = 0x9E3779B97F4A7C15ull ^ n;
    uint64_t b = 0xC2B2AE3D27D4EB4Full + n;
    uint32_t i = 0;

    for( ; i + 8 <= n; i += 8 )
    {
        uint64_t w;

        memcpy(&w, p + i, 8);
        a = (a ^ w) * 0x100000001B3ull;
        a ^= a >> 29;
        b = (b + w) * 0x9E3779B97F4A7C15ull;
        b ^= b >> 31;
    }
    for( ; i < n; i++ )
    {
        a = (a ^ p[i]) * 0x100000001B3ull;
        b = (b + p[i]) * 0x9E3779B97F4A7C15ull;
        b ^= b >> 31;
    }
    *h1 = a;
    *h2 = b;
}

static uint32_t
exact_memo_slot(
    const struct exact_memo* m,
    int32_t table,
    int32_t id)
{
    uint64_t k = ((uint64_t)(uint32_t)table << 32) | (uint32_t)id;

    k *= 0x9E3779B97F4A7C15ull;
    return (uint32_t)(k >> 32) & m->slot_mask;
}

static void
exact_memo_add(
    struct exact_memo* m,
    const struct exact_memo_entry* e)
{
    if( m->count == m->capacity )
    {
        m->capacity = m->capacity ? m->capacity * 2 : 4096;
        m->entries = realloc(m->entries, (size_t)m->capacity * sizeof(*m->entries));
        assert(m->entries);
    }
    m->entries[m->count++] = *e;
}

/* The slots, once every entry is in (a loaded memo is only read). */
static void
exact_memo_index(struct exact_memo* m)
{
    uint32_t capacity = 1024;

    while( capacity < (uint32_t)m->count * 2 )
        capacity *= 2;
    m->slots = calloc(capacity, sizeof(*m->slots));
    assert(m->slots);
    m->slot_mask = capacity - 1;
    for( int i = 0; i < m->count; i++ )
    {
        uint32_t slot = exact_memo_slot(m, m->entries[i].table, m->entries[i].id);

        while( m->slots[slot] )
            slot = (slot + 1) & m->slot_mask;
        m->slots[slot] = i + 1;
    }
}

static const struct exact_memo_entry*
exact_memo_find(
    const struct exact_memo* m,
    int32_t table,
    int32_t id)
{
    uint32_t slot;

    if( !m->slots )
        return NULL;
    slot = exact_memo_slot(m, table, id);
    while( m->slots[slot] )
    {
        const struct exact_memo_entry* e = &m->entries[m->slots[slot] - 1];

        if( e->table == table && e->id == id )
            return e;
        slot = (slot + 1) & m->slot_mask;
    }
    return NULL;
}

static int
exact_memo_same(
    const struct exact_memo_entry* a,
    const struct exact_memo_entry* b)
{
    return a->plain_size == b->plain_size && a->h1 == b->h1 && a->h2 == b->h2 &&
           a->compression == b->compression && a->trailer == b->trailer &&
           a->keyed == b->keyed &&
           (!a->keyed || memcmp(a->key, b->key, sizeof(a->key)) == 0);
}

static void
exact_memo_free(struct exact_memo* m)
{
    free(m->entries);
    free(m->slots);
    memset(m, 0, sizeof(*m));
}

static uint64_t
file_size64(const char* path)
{
    FILE* f = fopen(path, "rb");
    uint64_t size;

    if( !f )
        return 0;
    size = size64(f);
    fclose(f);
    return size;
}

/*
 * The build service keeps the memo in memory between builds
 * (cp_exact_memo_hold): what a finish writes is held instead of written (and
 * written too when `files`), and the next build's previous memo is the held
 * one. A held memo needs no identity: every entry it serves is checked against
 * the CRC of the bytes the previous cache holds (cp_exact_previous_container,
 * the finish's memo hit), so a memo of a build that published nothing, or
 * failed, can only miss.
 */
static struct
{
    int on;
    int files;
    int have;
    struct exact_memo memo;
    /* The memo held before this build's finish replaced it: restored when the
     * build fails after its finish (cp_exact_memo_settle), so a refused
     * build's groups are never the next build's previous ones. */
    int stashed;
    int before_have;
    struct exact_memo before;
} g_held;

static void exact_memo_index(struct exact_memo* m);
static int exact_memo_write(const struct exact_memo* m, const char* path, uint64_t dat2_size);

int
cp_exact_memo_write_held(
    const char* path,
    uint32_t generation)
{
    int on = g_held.on;
    int ok;

    assert(path);
    if( !g_held.have )
        return 0;
    g_held.on = 0;
    ok = exact_memo_write(&g_held.memo, path, EXACT_MEMO_GENERATION | generation);
    g_held.on = on;
    return ok;
}

void
cp_exact_memo_settle(int ok)
{
    if( !g_held.stashed )
        return;
    if( ok )
    {
        free(g_held.before.entries);
        free(g_held.before.slots);
    }
    else
    {
        free(g_held.memo.entries);
        free(g_held.memo.slots);
        g_held.memo = g_held.before;
        g_held.have = g_held.before_have;
    }
    memset(&g_held.before, 0, sizeof(g_held.before));
    g_held.before_have = 0;
    g_held.stashed = 0;
}

void
cp_exact_memo_hold(
    int on,
    int files)
{
    g_held.on = on;
    g_held.files = files;
    if( !on )
    {
        free(g_held.memo.entries);
        free(g_held.memo.slots);
        memset(&g_held.memo, 0, sizeof(g_held.memo));
        g_held.have = 0;
    }
}

/* Written as the host lays the structs out: the memo is read back only by the
 * same build of the same tool on the same machine, beside its own outputs. */
static int
exact_memo_write(
    const struct exact_memo* m,
    const char* path,
    uint64_t dat2_size)
{
    char temporary[1200];
    FILE* f;
    uint32_t count = (uint32_t)m->count;
    int ok;

    if( g_held.on )
    {
        if( !g_held.stashed )
        {
            g_held.before = g_held.memo;
            g_held.before_have = g_held.have;
            g_held.stashed = 1;
        }
        else
        {
            free(g_held.memo.entries);
            free(g_held.memo.slots);
        }
        memset(&g_held.memo, 0, sizeof(g_held.memo));
        g_held.memo.count = m->count;
        g_held.memo.capacity = m->count;
        g_held.memo.dat2_size = dat2_size;
        g_held.memo.entries = malloc((size_t)(m->count ? m->count : 1) * sizeof(*m->entries));
        assert(g_held.memo.entries);
        if( m->count )
            memcpy(g_held.memo.entries, m->entries, (size_t)m->count * sizeof(*m->entries));
        g_held.have = 1;
        if( !g_held.files )
            return 1;
    }
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    f = fopen(temporary, "wb");
    if( !f )
        return 0;
    ok = fwrite(EXACT_MEMO_MAGIC, 1, 8, f) == 8 && fwrite(&dat2_size, sizeof(dat2_size), 1, f) == 1 &&
         fwrite(&count, sizeof(count), 1, f) == 1 &&
         (count == 0 || fwrite(m->entries, sizeof(*m->entries), count, f) == count);
    if( fclose(f) != 0 )
        ok = 0;
    remove(path);
    if( ok && rename(temporary, path) != 0 )
        ok = 0;
    if( !ok )
        remove(temporary);
    return ok;
}

/* The memo at `path`, when it describes the cache in `cache_dir` as it is (its
 * dat2's size, as the build that wrote both recorded it). 1, or 0: no memo. */
static int
exact_memo_read(
    struct exact_memo* m,
    const char* path,
    const char* cache_dir)
{
    char magic[8];
    char dat2[1200];
    uint32_t count = 0;
    FILE* f = fopen(path, "rb");
    int ok;

    memset(m, 0, sizeof(*m));
    if( g_held.on && g_held.have )
    {
        if( f )
            fclose(f);
        *m = g_held.memo;
        m->slots = NULL;
        m->slot_mask = 0;
        m->entries = malloc((size_t)(m->count ? m->count : 1) * sizeof(*m->entries));
        assert(m->entries);
        if( m->count )
            memcpy(m->entries, g_held.memo.entries, (size_t)m->count * sizeof(*m->entries));
        m->capacity = m->count;
        exact_memo_index(m);
        return 1;
    }
    if( !f )
        return 0;
    ok = fread(magic, 1, 8, f) == 8 && memcmp(magic, EXACT_MEMO_MAGIC, 8) == 0 &&
         fread(&m->dat2_size, sizeof(m->dat2_size), 1, f) == 1 &&
         fread(&count, sizeof(count), 1, f) == 1 && count < 0x1000000u;
    if( ok && count )
    {
        m->entries = malloc((size_t)count * sizeof(*m->entries));
        assert(m->entries);
        m->capacity = (int)count;
        ok = fread(m->entries, sizeof(*m->entries), count, f) == count;
        m->count = ok ? (int)count : 0;
    }
    fclose(f);
    snprintf(dat2, sizeof(dat2), "%s/main_file_cache.dat2", cache_dir);
    /* A generation of the development store has no dat2: the memo names it
     * by its number instead (cp_exact_memo_identity). */
    if( ok && RSCache_Dat2OverlayPresent(cache_dir) )
    {
        struct RSCache_Dat2Overlay* overlay = RSCache_Dat2OverlayLoad(cache_dir, NULL, 0);

        ok = overlay && m->dat2_size == (EXACT_MEMO_GENERATION | overlay->generation);
        RSCache_Dat2OverlayFree(overlay);
    }
    else if( ok && file_size64(dat2) != m->dat2_size )
        ok = 0;
    if( !ok )
    {
        exact_memo_free(m);
        return 0;
    }
    exact_memo_index(m);
    return 1;
}

/* The previous build's client cache and its memo, opened on first use (the
 * asset stage's reuse, or the finish) and closed by the finish; and the
 * groups the asset stage took from it whole (their stored bytes ARE that
 * cache's container, so the finish neither decodes nor compresses them). */
static struct
{
    int tried;
    int have;
    /* The memo described the previous cache (have: the cache opened). */
    int memo_ok;
    struct cp_raw raw;
    struct exact_memo memo;
    uint64_t* through; /* (table << 32 | id) + 1, open addressing; 0 empty */
    uint32_t through_mask;
    int through_count;
} g_prev;

static int
exact_previous_open(struct CP_Ctx* ctx)
{
    if( g_prev.tried )
        return g_prev.have;
    g_prev.tried = 1;
    if( !ctx->exact_previous[0] )
        return 0;
    /* The previous cache opens without a memo too: its groups are what its
     * build wrote (a record type packed record by record reads its previous
     * group there); only the memo says how each was compressed. */
    cp_track_suspend();
    g_prev.memo_ok = ctx->exact_memo_in[0] && exact_memo_read(&g_prev.memo, ctx->exact_memo_in, ctx->exact_previous);
    g_prev.have = raw_open(&g_prev.raw, ctx->exact_previous);
    if( !g_prev.have && g_prev.memo_ok )
        exact_memo_free(&g_prev.memo);
    if( !g_prev.have )
        g_prev.memo_ok = 0;
    cp_track_resume();
    if( !g_prev.memo_ok )
        printf("  no memo of %s that matches it: every group is compressed\n",
               ctx->exact_previous);
    return g_prev.have;
}

static void
exact_previous_close(void)
{
    if( g_prev.have )
        raw_close(&g_prev.raw);
    exact_memo_free(&g_prev.memo);
    free(g_prev.through);
    memset(&g_prev, 0, sizeof(g_prev));
}

static uint32_t
through_slot(uint64_t key)
{
    return (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 32) & g_prev.through_mask;
}

static int
through_has(
    int table,
    int id)
{
    uint64_t key = (((uint64_t)(uint32_t)table << 32) | (uint32_t)id) + 1;
    uint32_t slot;

    if( !g_prev.through )
        return 0;
    slot = through_slot(key);
    while( g_prev.through[slot] )
    {
        if( g_prev.through[slot] == key )
            return 1;
        slot = (slot + 1) & g_prev.through_mask;
    }
    return 0;
}

static void
through_add(uint64_t key)
{
    uint32_t slot = through_slot(key);

    while( g_prev.through[slot] && g_prev.through[slot] != key )
        slot = (slot + 1) & g_prev.through_mask;
    if( !g_prev.through[slot] )
    {
        g_prev.through[slot] = key;
        g_prev.through_count++;
    }
}

void
cp_exact_passthrough(
    int table,
    int id)
{
    if( !g_prev.through || (uint32_t)(g_prev.through_count + 1) * 2 > g_prev.through_mask + 1 )
    {
        uint64_t* old = g_prev.through;
        uint32_t old_capacity = old ? g_prev.through_mask + 1 : 0;
        uint32_t capacity = old_capacity ? old_capacity * 2 : 4096;

        g_prev.through = calloc(capacity, sizeof(*g_prev.through));
        assert(g_prev.through);
        g_prev.through_mask = capacity - 1;
        g_prev.through_count = 0;
        for( uint32_t i = 0; i < old_capacity; i++ )
        {
            if( old[i] )
                through_add(old[i]);
        }
        free(old);
    }
    through_add((((uint64_t)(uint32_t)table << 32) | (uint32_t)id) + 1);
}

uint8_t*
cp_exact_container_payload(
    const uint8_t* container,
    uint32_t size,
    uint32_t* out_size)
{
    assert(container);
    assert(out_size);
    return container_payload(container, size, NULL, out_size);
}

uint8_t*
cp_exact_previous_container(
    struct CP_Ctx* ctx,
    int table,
    int id,
    uint32_t* out_size)
{
    const struct exact_memo_entry* entry;
    uint8_t* bytes;
    uint32_t body;

    assert(ctx);
    assert(out_size);
    *out_size = 0;
    if( !exact_previous_open(ctx) )
        return NULL;
    /* With no memo entry the bytes are taken unchecked: they are what the
     * previous build wrote (its memo only lacks them: a build with no memo
     * left the index alone). */
    entry = exact_memo_find(&g_prev.memo, table, id);
    cp_track_suspend();
    bytes = raw_read(&g_prev.raw, table, id, out_size);
    cp_track_resume();
    if( !bytes )
        return NULL;
    if( !entry )
        return bytes;
    body = container_end(bytes, *out_size);
    if( !body || (uint32_t)RSCache_Crc32Buffer(bytes, body) != entry->final_crc )
    {
        free(bytes);
        *out_size = 0;
        return NULL;
    }
    return bytes;
}

/* ---- what the statements state, asked before the finish ------------------------ */

/* Each table's statements, loaded on first ask and kept (the build service
 * asks them every build); cp_exact_stated_drop forgets them. */
static struct
{
    int loaded[CP_EXACT_TABLES];
    struct cp_exact_table tables[CP_EXACT_TABLES];
} g_stated;

void
cp_exact_stated_drop(void)
{
    for( int t = 0; t < CP_EXACT_TABLES; t++ )
    {
        if( g_stated.loaded[t] )
            exact_table_free(&g_stated.tables[t]);
    }
    memset(&g_stated, 0, sizeof(g_stated));
}

int
cp_exact_group_stated(
    struct CP_Ctx* ctx,
    int table,
    int id)
{
    assert(ctx);
    if( table < 0 || table >= CP_EXACT_TABLES || !ctx->cache.disk )
        return 0;
    if( !g_stated.loaded[table] )
    {
        char path[1400];

        exact_path(ctx, ctx->cache.disk, table, path, sizeof(path));
        cp_track_suspend();
        if( exact_table_load(path, &g_stated.tables[table]) < 0 )
            memset(&g_stated.tables[table], 0, sizeof(g_stated.tables[table]));
        cp_track_resume();
        g_stated.loaded[table] = 1;
    }
    return exact_find(&g_stated.tables[table], id) != NULL;
}

/* ---- side by side ------------------------------------------------------------- */

/* Workers: TORIRSPACK_THREADS, else the processors (at most 32). */
static int
parallel_workers(void)
{
    static int workers;
    const char* env;

    if( workers > 0 )
        return workers;
    env = getenv("TORIRSPACK_THREADS");
    if( env && atoi(env) > 0 )
        workers = atoi(env);
    else
    {
#ifdef _WIN32
        SYSTEM_INFO info;

        GetSystemInfo(&info);
        workers = (int)info.dwNumberOfProcessors;
#else
        long online = sysconf(_SC_NPROCESSORS_ONLN);

        workers = online > 0 ? (int)online : 1;
#endif
    }
    if( workers > 32 )
        workers = 32;
    if( workers < 1 )
        workers = 1;
    return workers;
}

struct parallel
{
    int count;
    int next;
    pthread_mutex_t lock;
    void (*fn)(void* user, int i);
    void* user;
};

static void*
parallel_worker(void* arg)
{
    struct parallel* p = arg;

    for( ;; )
    {
        int i;

        pthread_mutex_lock(&p->lock);
        i = p->next++;
        pthread_mutex_unlock(&p->lock);
        if( i >= p->count )
            break;
        p->fn(p->user, i);
    }
    return NULL;
}

void
cp_parallel_for(
    int count,
    void (*fn)(void* user, int i),
    void* user)
{
    pthread_t threads[32];
    struct parallel p;
    int workers = parallel_workers();
    int started = 0;

    assert(fn);
    if( count <= 0 )
        return;
    /* The checksums' tables are made on first use: made here, before any
     * worker could race to make them. */
    {
        uint8_t probe = 0;
        uint8_t digest[RSCACHE_WHIRLPOOL_DIGEST_SIZE];

        (void)RSCache_Crc32Buffer(&probe, 1);
        RSCache_Whirlpool(&probe, 1, digest);
    }
    if( workers > count )
        workers = count;
    memset(&p, 0, sizeof(p));
    p.count = count;
    p.fn = fn;
    p.user = user;
    pthread_mutex_init(&p.lock, NULL);
    for( int w = 1; w < workers; w++ )
    {
        if( pthread_create(&threads[started], NULL, parallel_worker, &p) != 0 )
            break;
        started++;
    }
    parallel_worker(&p);
    for( int w = 0; w < started; w++ )
        pthread_join(threads[w], NULL);
    pthread_mutex_destroy(&p.lock);
}

/* ---- the finish, side by side ---------------------------------------------- */

/* The groups one pass of the finish holds at once: bounded, the largest index
 * (63,000 models) is not all in memory. */
#define FINISH_BATCH 4096

struct finish_job
{
    int id;
    /* Not in the packed folder: inherited from the previous generation
     * (a partial build's PackBuild entered its previous entry, or found the
     * container it made the previous one's); its entry stands as it is. */
    int inherited;
    uint8_t* bytes;
    uint32_t size;
    const struct cp_exact_group* g;
    int32_t* key;
    const struct exact_memo_entry* through;
    int decode;
    /* finish_decode */
    uint8_t* plain;
    uint32_t plain_size;
    struct exact_memo_entry entry;
    /* the memo's previous container, or finish_encode's */
    uint8_t* encoded;
    uint32_t final_size;
    /* finish_encode: the bytes written and what the table says of them */
    const uint8_t* final;
    uint32_t body;
    uint32_t crc;
    int uncompressed;
    uint8_t whirlpool[RSCACHE_WHIRLPOOL_DIGEST_SIZE];
};

struct finish_batch
{
    struct finish_job* jobs;
    int count;
    int flags;
};

static void
finish_decode(
    void* user,
    int i)
{
    struct finish_batch* batch = user;
    struct finish_job* job = &batch->jobs[i];
    const struct cp_exact_group* g = job->g;

    if( job->through )
    {
        uint32_t body = container_end(job->bytes, job->size);

        if( body && (uint32_t)RSCache_Crc32Buffer(job->bytes, body) == job->through->final_crc )
            return;
        /* Not the bytes its memo recorded: decoded like any other. */
        job->through = NULL;
        job->decode = 1;
    }
    if( !job->decode )
        return;
    /* A writer stores a keyed group plain or encrypted (a base copy): try it
     * as stored first. */
    job->plain = container_payload(job->bytes, job->size, NULL, &job->plain_size);
    if( !job->plain && job->key )
        job->plain = container_payload(job->bytes, job->size, job->key, &job->plain_size);
    if( !job->plain )
        return;
    job->entry.plain_size = job->plain_size;
    exact_plain_hash(job->plain, job->plain_size, &job->entry.h1, &job->entry.h2);
    job->entry.compression = g->compression;
    job->entry.trailer = g->trailer;
    job->entry.keyed = job->key != NULL;
    if( job->key )
        memcpy(job->entry.key, job->key, sizeof(job->entry.key));
}

static void
finish_encode(
    void* user,
    int i)
{
    struct finish_batch* batch = user;
    struct finish_job* job = &batch->jobs[i];
    const struct cp_exact_group* g = job->g;

    job->uncompressed = -1;
    if( job->inherited )
        return;
    if( job->decode && !job->encoded )
    {
        uint32_t bound = RSCache_ContainerExactBound(job->plain_size, g->compression);

        job->encoded = malloc(bound);
        assert(job->encoded);
        job->final_size = RSCache_ContainerEncodeExact(job->encoded, bound, job->plain,
                                                       job->plain_size, g->compression,
                                                       g->trailer >= 0, g->trailer, job->key);
    }
    if( job->through )
        job->uncompressed = (int)job->through->plain_size;
    else if( job->decode )
        job->uncompressed = (int)job->plain_size;
    if( job->decode )
        job->final = job->encoded;
    else
    {
        job->final = job->bytes;
        job->final_size = job->size;
    }
    job->body = container_end(job->final, job->final_size);
    if( !job->body )
        return;
    /* A group taken whole was checked against its recorded CRC already. */
    job->crc = job->through ? job->through->final_crc
                            : (uint32_t)RSCache_Crc32Buffer(job->final, job->body);
    if( job->uncompressed < 0 )
        job->uncompressed = job->final[0] == 0 ? (int)be32(job->final + 1)
                                               : (int)be32(job->final + 5);
    if( batch->flags & RSCACHE_REFTABLE_FLAG_WHIRLPOOL )
        RSCache_Whirlpool(job->final, job->body, job->whirlpool);
}

int
cp_exact_finish(
    struct CP_Ctx* ctx,
    const char* out_dir)
{
    assert(ctx);
    assert(out_dir);
    struct RSCache_Dat2Disk* disk = ctx->cache.disk;
    int maps_table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_MAPS);
    char tmp[1200];
    struct cp_raw in;
    struct cp_rawout out;
    struct exact_memo memo_out;
    int have_previous;
    long memo_hits = 0;
    long passed_through = 0;
    long inherited = 0;

    /* The library's write path holds this directory's files open. */
    RSCache_Dat2DiskWriteFlush();
    memset(&memo_out, 0, sizeof(memo_out));
    have_previous = exact_previous_open(ctx);

    /* A partial build that left every index to the previous generation
     * wrote no cache: nothing to re-state, and the memo carries over whole. */
    if( ctx->gen_partial )
    {
        char packed[1200];
        FILE* probe;

        snprintf(packed, sizeof(packed), "%s/main_file_cache.dat2", out_dir);
        probe = fopen(packed, "rb");
        if( probe )
            fclose(probe);
        else
        {
            if( have_previous && ctx->exact_memo_out[0] )
            {
                for( int i = 0; i < g_prev.memo.count; i++ )
                    exact_memo_add(&memo_out, &g_prev.memo.entries[i]);
                if( !exact_memo_write(&memo_out, ctx->exact_memo_out, EXACT_MEMO_GENERATION | ctx->gen_number) )
                    return 0;
            }
            exact_memo_free(&memo_out);
            exact_previous_close();
            printf("  every index left to the previous generation: nothing re-stated\n");
            return 1;
        }
    }
    snprintf(tmp, sizeof(tmp), "%s/exact.tmp", out_dir);
    if( !mkdir_one(tmp) )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", tmp);
        return 0;
    }
    if( !raw_open(&in, out_dir) )
    {
        fprintf(stderr, "cachepack: cannot read the packed cache in %s\n", out_dir);
        return 0;
    }
    if( !rawout_open(&out, tmp) )
    {
        fprintf(stderr, "cachepack: cannot write %s\n", tmp);
        raw_close(&in);
        return 0;
    }

    int ok = 1;
    long restated = 0, kept = 0, missing = 0, extra_tables = 0;
    int tables_stated = 0;
    {
        char where[1100];
        cp_state_path(ctx, "*.groups", where, sizeof(where));
        if( ctx->statements_stated )
            printf("Re-stating the cache from the revconfig's [statements]\n");
        else
            printf("Re-stating the cache from %s\n", where);
    }

    for( int t = 0; ok && t < CP_EXACT_TABLES; t++ )
    {
        char path[1400];
        struct cp_exact_table st;
        exact_path(ctx, disk, t, path, sizeof(path));
        int loaded = exact_table_load(path, &st);
        if( loaded < 0 )
        {
            ok = 0;
            break;
        }

        uint32_t table_size = 0;
        uint8_t* table_raw;

        /* Left to the previous generation (cachepack.h, gen_partial): its
         * memo entries carry over, so a later build still takes its groups. */
        if( ctx->gen_partial && t < 64 && (ctx->gen_skipped & ((uint64_t)1 << t)) )
        {
            if( have_previous && ctx->exact_memo_out[0] )
            {
                for( int i = 0; i < g_prev.memo.count; i++ )
                    if( g_prev.memo.entries[i].table == t )
                        exact_memo_add(&memo_out, &g_prev.memo.entries[i]);
            }
            exact_table_free(&st);
            continue;
        }
        table_raw = raw_read(&in, CP_EXACT_MASTER, t, &table_size);
        if( !table_raw )
        {
            if( loaded > 0 && st.group_count > 0 )
            {
                fprintf(stderr, "cachepack: %s states %d group(s) of idx%d and the packed cache "
                                "has no such index\n",
                        path, st.group_count, t);
                missing += st.group_count;
                ok = 0;
            }
            exact_table_free(&st);
            continue;
        }

        if( loaded == 0 )
        {
            /* An index the tree does not state: carried as packed. */
            for( int g = 0; ok && (uint64_t)(g + 1) * 6u <= in.idx_size[t]; g++ )
            {
                uint32_t size = 0;
                uint8_t* bytes = raw_read(&in, t, g, &size);
                if( !bytes )
                    continue;
                ok = rawout_put(&out, t, g, bytes, size);
                free(bytes);
                kept++;
            }
            if( ok )
                ok = rawout_put(&out, CP_EXACT_MASTER, t, table_raw, table_size);
            free(table_raw);
            extra_tables++;
            continue;
        }
        tables_stated++;

        uint32_t payload_size = 0;
        uint8_t* payload = container_payload(table_raw, table_size, NULL, &payload_size);
        free(table_raw);
        struct RSCache_ReferenceTable* rt =
            payload ? RSCache_ReferenceTableNewDecode((char*)payload, (int)payload_size) : NULL;
        free(payload);
        if( !rt )
        {
            fprintf(stderr, "cachepack: the packed reference table of idx%d does not decode\n", t);
            exact_table_free(&st);
            ok = 0;
            break;
        }
        RSCache_ReferenceTableEdit(rt);

        /* Stated groups the packed table lacks. */
        for( int i = 0; i < st.group_count; i++ )
        {
            int id = st.groups[i].id;
            if( id >= rt->archive_count || !RSCache_ReferenceTableHasArchive(rt, id) )
            {
                if( missing < 10 )
                    fprintf(stderr, "cachepack: idx%d group %d is stated in %s and was not "
                                    "packed\n",
                            t, id, path);
                missing++;
            }
        }

        rt->format = st.protocol;
        rt->version = st.version;
        /* Whirlpool slots and size arrays are made on demand below. */
        rt->flags = st.flags;

        /* In batches: the file reads, the memo and the writes in id order on
         * this thread, the decoding, hashing, compressing and checksums of a
         * batch's groups side by side (cp_parallel_for); the bytes and the
         * table are the ones the one-at-a-time loop wrote. */
        for( int first = 0; ok && first < rt->id_count; first += FINISH_BATCH )
        {
            int count = rt->id_count - first < FINISH_BATCH ? rt->id_count - first : FINISH_BATCH;
            struct finish_batch batch;

            memset(&batch, 0, sizeof(batch));
            batch.jobs = calloc((size_t)count, sizeof(*batch.jobs));
            assert(batch.jobs);
            batch.count = count;
            batch.flags = st.flags;
            for( int k = 0; ok && k < count; k++ )
            {
                struct finish_job* job = &batch.jobs[k];
                int id = rt->ids[first + k];

                job->id = id;
                job->bytes = raw_read(&in, t, id, &job->size);
                if( !job->bytes && ctx->gen_partial )
                {
                    job->inherited = 1;
                    job->g = exact_find(&st, id);
                    continue;
                }
                if( !job->bytes )
                {
                    fprintf(stderr, "cachepack: idx%d group %d is in the packed table and not "
                                    "in the packed cache\n",
                            t, id);
                    ok = 0;
                    break;
                }
                job->g = exact_find(&st, id);
                job->key = job->g ? group_key(t, maps_table, id) : NULL;
                job->through = job->g && have_previous && through_has(t, id)
                                   ? exact_memo_find(&g_prev.memo, t, id)
                                   : NULL;
                /* Taken whole from the previous cache by the asset stage,
                 * which checked its CRC: when the statement is the one it was
                 * made under, those bytes are the re-stated container already. */
                if( job->through &&
                    (job->through->compression != job->g->compression ||
                     job->through->trailer != job->g->trailer ||
                     job->through->keyed != (job->key != NULL) ||
                     (job->through->keyed &&
                      memcmp(job->through->key, job->key, sizeof(job->through->key)) != 0)) )
                    job->through = NULL;
                /* And they are what was recorded (finish_decode checks the
                 * CRC side by side): a stage that marked a group and then
                 * packed it afresh leaves other bytes here. */
                job->decode = job->g && !job->through;
                job->entry.table = t;
                job->entry.id = id;
            }
            if( ok )
                cp_parallel_for(count, finish_decode, &batch);
            /* The memo: a stated group with the payload, compression, trailer
             * and key it had takes the previous container. */
            for( int k = 0; ok && k < count; k++ )
            {
                struct finish_job* job = &batch.jobs[k];
                const struct exact_memo_entry* hit;

                if( !job->decode )
                    continue;
                if( !job->plain )
                {
                    fprintf(stderr, "cachepack: idx%d group %d does not decode%s\n", t, job->id,
                            job->key ? " with or without its key" : "");
                    ok = 0;
                    break;
                }
                hit = have_previous ? exact_memo_find(&g_prev.memo, t, job->id) : NULL;
                if( hit && exact_memo_same(hit, &job->entry) )
                {
                    cp_track_suspend();
                    job->encoded = raw_read(&g_prev.raw, t, job->id, &job->final_size);
                    cp_track_resume();
                }
                if( job->encoded )
                {
                    uint32_t reused_body = container_end(job->encoded, job->final_size);

                    if( !reused_body ||
                        (uint32_t)RSCache_Crc32Buffer(job->encoded, reused_body) != hit->final_crc )
                    {
                        free(job->encoded);
                        job->encoded = NULL;
                    }
                }
                if( job->encoded )
                    memo_hits++;
            }
            if( ok )
                cp_parallel_for(count, finish_encode, &batch);
            for( int k = 0; ok && k < count; k++ )
            {
                struct finish_job* job = &batch.jobs[k];
                const struct cp_exact_group* g = job->g;
                int id = job->id;
                int uncompressed = job->uncompressed;

                if( job->inherited )
                {
                    const struct exact_memo_entry* before =
                        have_previous ? exact_memo_find(&g_prev.memo, t, id) : NULL;

                    if( g && before && ctx->exact_memo_out[0] )
                        exact_memo_add(&memo_out, before);
                    inherited++;
                    continue;
                }
                if( job->through )
                {
                    if( ctx->exact_memo_out[0] )
                        exact_memo_add(&memo_out, job->through);
                    memo_hits++;
                    passed_through++;
                }
                else if( g && ctx->exact_memo_out[0] )
                    exact_memo_add(&memo_out, &job->entry);
                if( g )
                {
                    struct RSCache_ReferenceTableArchive* a = &rt->archives[id];

                    a->version = g->version;
                    if( st.flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS )
                    {
                        RSCache_ReferenceTableSetIdentifier(rt, id, g->name_hash);
                        if( g->file_count != a->children.count )
                        {
                            fprintf(stderr, "cachepack: idx%d group %d states %d file name "
                                            "hash(es) and was packed with %d file(s)\n",
                                    t, id, g->file_count, a->children.count);
                            ok = 0;
                        }
                        else
                        {
                            if( !RSCache_ReferenceTableChildNameHashesPooled(
                                    rt, a->children.name_hashes) )
                                free(a->children.name_hashes);
                            a->children.name_hashes =
                                malloc((size_t)(g->file_count ? g->file_count : 1) * sizeof(int));
                            assert(a->children.name_hashes);
                            memcpy(a->children.name_hashes, g->file_name_hashes,
                                   (size_t)g->file_count * sizeof(int));
                        }
                    }
                    restated++;
                }
                else
                    kept++;
                if( ok && !job->body )
                {
                    fprintf(stderr, "cachepack: idx%d group %d is not a container\n", t, id);
                    ok = 0;
                }
                if( ok )
                {
                    rt->archives[id].crc = (int)job->crc;
                    if( g && ctx->exact_memo_out[0] )
                        memo_out.entries[memo_out.count - 1].final_crc = job->crc;
                    if( st.flags & RSCACHE_REFTABLE_FLAG_SIZES )
                        RSCache_ReferenceTableSetSizes(rt, id, (int)job->body, uncompressed);
                    if( st.flags & RSCACHE_REFTABLE_FLAG_WHIRLPOOL )
                        memcpy(RSCache_ReferenceTableWhirlpoolSlot(rt, id), job->whirlpool,
                               sizeof(job->whirlpool));
                    ok = rawout_put(&out, t, id, job->final, job->final_size);
                }
            }
            for( int k = 0; k < count; k++ )
            {
                free(batch.jobs[k].bytes);
                free(batch.jobs[k].plain);
                free(batch.jobs[k].encoded);
            }
            free(batch.jobs);
        }

        if( ok )
        {
            uint32_t bound = RSCache_ReferenceTableEncodeBound(rt);
            uint8_t* table = malloc(bound ? bound : 1);
            assert(table);
            uint32_t n = RSCache_ReferenceTableEncode(rt, table, bound);
            assert(n > 0);
            uint32_t cbound = RSCache_ContainerExactBound(n, st.compression);
            uint8_t* container = malloc(cbound);
            assert(container);
            uint32_t cn = RSCache_ContainerEncodeExact(container, cbound, table, n, st.compression,
                                                       false, 0, NULL);
            ok = rawout_put(&out, CP_EXACT_MASTER, t, container, cn);
            free(container);
            free(table);
        }
        RSCache_ReferenceTableFree(rt);
        exact_table_free(&st);
    }

    raw_close(&in);
    exact_previous_close();
    if( !rawout_close(&out) )
        ok = 0;

    if( ok )
    {
        /* Replace the packed files with the re-stated ones. An idx the pass did
         * not write (an index with no groups) is removed with them. */
        for( int t = 0; t <= CP_EXACT_MASTER; t++ )
        {
            char from[1400], to[1400];
            snprintf(from, sizeof(from), "%s/main_file_cache.idx%d", tmp, t);
            snprintf(to, sizeof(to), "%s/main_file_cache.idx%d", out_dir, t);
            FILE* probe = fopen(from, "rb");
            if( probe )
            {
                fclose(probe);
                remove(to);
                if( rename(from, to) != 0 )
                    ok = 0;
            }
        }
        char from[1400], to[1400];
        snprintf(from, sizeof(from), "%s/main_file_cache.dat2", tmp);
        snprintf(to, sizeof(to), "%s/main_file_cache.dat2", out_dir);
        remove(to);
        if( rename(from, to) != 0 )
            ok = 0;
        if( ok )
            rmdir_one(tmp);
        if( ok && ctx->exact_memo_out[0] &&
            !exact_memo_write(&memo_out, ctx->exact_memo_out,
                              ctx->gen_number ? (EXACT_MEMO_GENERATION | ctx->gen_number) : file_size64(to)) )
        {
            fprintf(stderr, "cachepack: cannot write %s\n", ctx->exact_memo_out);
            ok = 0;
        }

        /* The keys the loc groups were encrypted with, where a world's server
         * and client look for them. */
        char keys[1200];
        keys_path(ctx, keys, sizeof(keys));
        snprintf(to, sizeof(to), "%s/xteas.json", out_dir);
        FILE* probe = fopen(keys, "rb");
        if( probe )
        {
            fclose(probe);
            if( !copy_file(keys, to) )
                ok = 0;
        }
    }

    exact_memo_free(&memo_out);
    printf("  %d table(s) stated: %ld group(s) re-stated, %ld kept as packed (new to the tree or "
           "in an unstated index, %ld such index(es)), %ld stated and not packed, %ld inherited from "
           "the previous generation\n",
           tables_stated, restated, kept, extra_tables, missing, inherited);
    if( have_previous )
        printf("  %ld of the re-stated group(s) taken from %s (same payload, compression, "
               "trailer and key; %ld of them never decoded)\n",
               memo_hits, ctx->exact_previous, passed_through);
    /* A labelled revision's own build: its client config groups are the
     * cache's, checked against the crcs its unpack wrote (cp_organize.h). */
    if( ok && missing == 0 && !cp_client_crcs_check(ctx, out_dir) )
        ok = 0;
    return ok && missing == 0;
}

/* ------------------------------------------------------------------------ */
/* cachepack exact: the comparison                                           */
/* ------------------------------------------------------------------------ */

static int
group_ids(
    struct cp_raw* r,
    int t,
    int** out)
{
    int n = 0, cap = 0;
    *out = NULL;
    for( int g = 0; (uint64_t)(g + 1) * 6u <= r->idx_size[t]; g++ )
    {
        const uint8_t* e = r->idx[t] + (uint64_t)g * 6u;
        if( !e[3] && !e[4] && !e[5] )
            continue;
        if( n == cap )
        {
            cap = cap ? cap * 2 : 1024;
            *out = realloc(*out, (size_t)cap * sizeof(int));
            assert(*out);
        }
        (*out)[n++] = g;
    }
    return n;
}

long
cp_exact_compare(
    const char* expected_dir,
    const char* actual_dir,
    int examples)
{
    struct cp_raw a, b;
    assert(expected_dir);
    assert(actual_dir);
    if( !raw_open(&a, expected_dir) )
    {
        fprintf(stderr, "cachepack: cannot read %s\n", expected_dir);
        return -1;
    }
    if( !raw_open(&b, actual_dir) )
    {
        fprintf(stderr, "cachepack: cannot read %s\n", actual_dir);
        raw_close(&a);
        return -1;
    }

    long differences = 0;
    long total_same = 0, total_differ = 0, total_missing = 0, total_extra = 0;
    int tables_same = 0, tables_differ = 0;
    uint32_t master_a = 0, master_b = 0;

    printf("%-6s %8s %10s %9s %8s %7s  %s\n", "index", "groups", "identical", "differing",
           "missing", "extra", "reference table");
    for( int t = 0; t < CP_EXACT_TABLES; t++ )
    {
        uint32_t ta_size = 0, tb_size = 0;
        uint8_t* ta = raw_read(&a, CP_EXACT_MASTER, t, &ta_size);
        uint8_t* tb = raw_read(&b, CP_EXACT_MASTER, t, &tb_size);
        int* ia;
        int* ib;
        int na = group_ids(&a, t, &ia);
        int nb = group_ids(&b, t, &ib);
        if( !ta && !tb && !na && !nb )
        {
            free(ia);
            free(ib);
            continue;
        }

        long same = 0, differ = 0, missing = 0, extra = 0;
        int shown = 0;
        int i = 0, j = 0;
        while( i < na || j < nb )
        {
            if( j >= nb || (i < na && ia[i] < ib[j]) )
            {
                if( shown++ < examples )
                    printf("         idx%d group %d: missing\n", t, ia[i]);
                missing++;
                i++;
                continue;
            }
            if( i >= na || ib[j] < ia[i] )
            {
                if( shown++ < examples )
                    printf("         idx%d group %d: not in the expected cache\n", t, ib[j]);
                extra++;
                j++;
                continue;
            }
            uint32_t sa = 0, sb = 0;
            uint8_t* ga = raw_read(&a, t, ia[i], &sa);
            uint8_t* gb = raw_read(&b, t, ib[j], &sb);
            if( ga && gb && sa == sb && memcmp(ga, gb, sa) == 0 )
                same++;
            else
            {
                if( shown++ < examples )
                {
                    uint32_t pa = 0, pb = 0;
                    uint8_t* da = ga ? container_payload(ga, sa, NULL, &pa) : NULL;
                    uint8_t* db = gb ? container_payload(gb, sb, NULL, &pb) : NULL;
                    uint32_t ea = ga ? container_end(ga, sa) : 0;
                    uint32_t eb = gb ? container_end(gb, sb) : 0;
                    const char* why = "trailer differs";
                    if( !da || !db )
                        why = "does not decode";
                    else if( pa != pb || memcmp(da, db, pa) != 0 )
                        why = "payload differs";
                    else if( ga[0] != gb[0] )
                        why = "compression differs";
                    else if( ea != eb || memcmp(ga, gb, ea) != 0 )
                        why = "compressed bytes differ";
                    printf("         idx%d group %d: %s (%u / %u bytes stored)\n", t, ia[i], why,
                           sa, sb);
                    free(da);
                    free(db);
                }
                differ++;
            }
            free(ga);
            free(gb);
            i++;
            j++;
        }

        int table_same = ta && tb && ta_size == tb_size && memcmp(ta, tb, ta_size) == 0;
        uint32_t ca = ta ? RSCache_Crc32Buffer(ta, ta_size) : 0;
        uint32_t cb = tb ? RSCache_Crc32Buffer(tb, tb_size) : 0;
        {
            uint8_t be_a[4] = { (uint8_t)(ca >> 24), (uint8_t)(ca >> 16), (uint8_t)(ca >> 8), (uint8_t)ca };
            uint8_t be_b[4] = { (uint8_t)(cb >> 24), (uint8_t)(cb >> 16), (uint8_t)(cb >> 8), (uint8_t)cb };
            master_a = RSCache_Crc32(master_a, be_a, 4);
            master_b = RSCache_Crc32(master_b, be_b, 4);
        }
        printf("%-6d %8d %10ld %9ld %8ld %7ld  %s (crc %08x / %08x)\n", t, na, same, differ,
               missing, extra, table_same ? "identical" : "DIFFERS", ca, cb);
        total_same += same;
        total_differ += differ;
        total_missing += missing;
        total_extra += extra;
        if( table_same )
            tables_same++;
        else
            tables_differ++;
        differences += differ + missing + extra + (table_same ? 0 : 1);
        free(ta);
        free(tb);
        free(ia);
        free(ib);
    }
    printf("%-6s %8s %10ld %9ld %8ld %7ld  %d of %d identical\n", "total", "", total_same,
           total_differ, total_missing, total_extra, tables_same, tables_same + tables_differ);
    printf("master index crc (crc32 over each reference table's crc): expected %08x, packed %08x\n",
           master_a, master_b);
    raw_close(&a);
    raw_close(&b);
    return differences;
}

/* ------------------------------------------------------------------------ */
/* cachepack exact --cache DIR --revconfig FILE [--output NAME] [--tmp DIR]  */
/* ------------------------------------------------------------------------ */

static int
file_exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int
remove_cache_files(const char* dir)
{
    char path[1400];
    for( int t = 0; t <= 255; t++ )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, t);
        remove(path);
    }
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    remove(path);
    snprintf(path, sizeof(path), "%s/xteas.json", dir);
    remove(path);
    return 1;
}

int
cp_exact_command(
    int argc,
    char** argv)
{
    const char* cache = NULL;
    const char* rev = NULL;
    const char* revconfig = NULL;
    const char* output = NULL;
    const char* tmp = "build/cachepack_exact";
    int examples = 5;

    for( int i = 2; i < argc; i++ )
    {
        if( i + 1 >= argc )
        {
            fprintf(stderr, "cachepack exact: %s needs a value\n", argv[i]);
            return 2;
        }
        if( strcmp(argv[i], "--cache") == 0 )
            cache = argv[++i];
        else if( strcmp(argv[i], "--rev") == 0 )
            rev = argv[++i];
        else if( strcmp(argv[i], "--src") == 0 )
        {
            fprintf(stderr, "cachepack exact: --src is gone: name the world, --revconfig "
                            "<content>/pack/<world>/pack_revconfig_<world>.ini (no --output: "
                            "its tree packed with no base)\n");
            return 2;
        }
        else if( strcmp(argv[i], "--revconfig") == 0 )
            revconfig = argv[++i];
        else if( strcmp(argv[i], "--output") == 0 )
            output = argv[++i];
        else if( strcmp(argv[i], "--tmp") == 0 )
            tmp = argv[++i];
        else if( strcmp(argv[i], "--examples") == 0 )
            examples = atoi(argv[++i]);
        else
        {
            fprintf(stderr, "cachepack exact: unknown option %s\n", argv[i]);
            return 2;
        }
    }
    if( !cache || !revconfig )
    {
        fprintf(stderr, "usage: cachepack exact --cache DIR --revconfig FILE [--rev NAME] "
                        "[--tmp DIR] [--examples N]\n"
                        "         (the world's tree packed with no base)\n"
                        "       cachepack exact --cache DIR --revconfig FILE --output NAME "
                        "[--rev NAME] [--tmp DIR] [--examples N]\n"
                        "         (one output of the world's layout, packed with --exact)\n");
        return 2;
    }

    /* Packed by this same executable, as its own process: a pack is the
     * whole of main(), with process-wide state (the key table, the write
     * handles) that a second run in one process would inherit. From --src,
     * no --base, so nothing can come from anywhere but the tree. From a pack
     * revconfig, --exact: no base cache is read (an empty stand-in replaces
     * it) and every group and table is stated from the revision's statements. */
    char out[1300];
    char gamevals[1300];
    char command[6000];
    mkdir_one(tmp);
    snprintf(out, sizeof(out), "%s/packed", tmp);
    mkdir_one(out);
    remove_cache_files(out);
    if( !output )
    {
        /* The world's gameval groups are indexed by its own pack file,
         * 24_gamevals.pack (an unpack writes one when the cache has the
         * table): with one, the pack writes idx24. */
        struct CP_Ctx tree;
        char err[1600];

        memset(&tree, 0, sizeof(tree));
        if( !cp_tree_open(&tree, revconfig, rev, err, sizeof(err)) )
        {
            fprintf(stderr, "cachepack exact: %s\n", err);
            return 2;
        }
        {
            char world[1100];

            cp_tree_dir(world, sizeof(world), tree.srcdir, "pack");
            snprintf(gamevals, sizeof(gamevals), "%s/24_gamevals.pack", world);
        }
        free(tree.statement_names);
        free(tree.statement_paths);
        snprintf(command, sizeof(command),
                 "\"%s\" pack --revconfig \"%s\" --out \"%s\" --assets%s%s%s%s", argv[0],
                 revconfig, out, file_exists(gamevals) ? " --gamevals" : "", rev ? " --rev \"" : "",
                 rev ? rev : "", rev ? "\"" : "");
    }
    else
        snprintf(command, sizeof(command),
                 "\"%s\" pack --revconfig \"%s\" --output \"%s\" --out \"%s\" --exact%s%s%s",
                 argv[0], revconfig, output, out, rev ? " --rev \"" : "", rev ? rev : "",
                 rev ? "\"" : "");
    printf("cachepack exact: %s\n", command);
    fflush(stdout);
    int rc = system(command);
    if( rc == -1 || !WIFEXITED(rc) )
    {
        fprintf(stderr, "cachepack exact: pack did not run to its end (status %d)\n", rc);
        return 2;
    }
    if( WEXITSTATUS(rc) != 0 )
        printf("cachepack exact: pack exited %d, reporting errors above; what it wrote is "
               "compared below all the same\n",
               WEXITSTATUS(rc));

    printf("\ncachepack exact: %s (expected) against %s (packed %s)\n", cache, out,
           !output ? "the tree with no base" : "from the pack revconfig, re-stated");
    long differences = cp_exact_compare(cache, out, examples);
    if( differences < 0 )
        return 2;
    if( differences > 0 )
    {
        printf("cachepack exact: FAIL, %ld difference(s)\n", differences);
        return 1;
    }
    printf("cachepack exact: PASS, the tree packs back to %s byte for byte\n", cache);
    return 0;
}
