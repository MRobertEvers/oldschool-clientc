/*
 * The pack builder (rscache_packbuild.h): a pack revconfig layout and a source
 * of bytes in, a complete dat2 cache out. The same small layout is built
 * through the file-backed source over a scratch directory and through an
 * in-memory source, then read back with the dat2disk and archive readers:
 * every group's files byte for byte, the reference tables, group and file ids
 * past 65535 (the extended sector header and protocol 7), the version
 * trailer, and the master index CRC the build returns.
 *
 * Output names here ("client", "server") are this test's; rscache gives them
 * no meaning.
 */

#include "rscache.h"
#include "rscache_test.h"

#include "archive.h"
#include "checksum.h"
#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"
#include "rscache_packbuild.h"
#include "rscache_packrevconfig.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_dir[512];
static uint8_t g_big[3000];

static void
path_of(
    char* out,
    size_t size,
    const char* rel)
{
    snprintf(out, size, "%s/%s", g_dir, rel);
}

static void
mkdirs(const char* rel)
{
    char path[1024];

    path_of(path, sizeof(path), rel);
    for( char* c = path + strlen(g_dir) + 1; *c; c++ )
    {
        if( *c == '/' )
        {
            *c = '\0';
            mkdir(path, 0755);
            *c = '/';
        }
    }
    mkdir(path, 0755);
}

static void
put_bytes(
    const char* rel,
    const void* data,
    size_t length)
{
    char path[1024];
    FILE* file;

    path_of(path, sizeof(path), rel);
    file = fopen(path, "wb");
    if( !file )
    {
        perror(path);
        exit(2);
    }
    fwrite(data, 1, length, file);
    fclose(file);
}

static void
put(
    const char* rel,
    const char* text)
{
    put_bytes(rel, text, strlen(text));
}

static int
ends_with(
    const char* text,
    const char* suffix)
{
    size_t a = strlen(text);
    size_t b = strlen(suffix);

    return a >= b && strcmp(text + a - b, suffix) == 0;
}

static int32_t
name_hash(const char* name)
{
    char copy[256];

    snprintf(copy, sizeof(copy), "%s", name);
    return (int32_t)RSCache_ArchiveNameHashDat2(copy);
}

/* ---- the content --------------------------------------------------------- */

/* Every file of the layout: a record's by name, any other group's by id. */
struct content
{
    uint32_t index;
    const char* group;
    const char* record;
    uint32_t file;
    const uint8_t* data;
    uint32_t size;
    /* The outputs that hold it: 1 client, 2 server. */
    uint32_t outputs;
};

#define TEXT(s) (const uint8_t*)(s), (uint32_t)(sizeof(s) - 1)

static struct content g_content[] = {
    { 2, "npc", "hans", 0, TEXT("hans' definition"), 3 },
    { 2, "npc", "far", 70000, TEXT("a record past 65535"), 3 },
    { 2, "npc", "new_one", 70001, TEXT("pinned after the far one"), 3 },
    { 2, "npc", "boss", 70002, TEXT("only one output's"), 2 },
    { 7, "single", NULL, 0, TEXT("a one-file group is its bytes"), 3 },
    { 7, "big_group", NULL, 0, NULL, 0, 3 },
    { 7, "multi", NULL, 0, TEXT("m0"), 3 },
    { 7, "multi", NULL, 3, TEXT(""), 3 },
    { 7, "multi", NULL, 65537, TEXT("file 65537 of a multi-file group"), 3 },
    { 12, "scripts/a", NULL, 0, TEXT("script a"), 2 },
};
#define CONTENT_COUNT ((int)(sizeof(g_content) / sizeof(g_content[0])))

static const struct
{
    uint32_t index;
    const char* name;
    uint32_t id;
} g_groups[] = {
    { 2, "npc", 9 },        { 7, "single", 0 }, { 7, "big_group", 70000 },
    { 7, "multi", 70001 },  { 12, "scripts/a", 0 },
};
#define GROUP_COUNT ((int)(sizeof(g_groups) / sizeof(g_groups[0])))

static void
write_layout(void)
{
    char rel[256];

    for( int i = 0; i < (int)sizeof(g_big); i++ )
        g_big[i] = (uint8_t)(i * 7 ^ (i >> 3));
    g_content[5].data = g_big;
    g_content[5].size = sizeof(g_big);

    mkdirs("layout");
    put("layout/pack_revconfig.ini",
        "[pack]\nrevision = 1\n"
        "[dat2_pack:client]\nmaster_index = 255\n2 = 2.pack\n7 = 7.pack\n"
        "[dat2_pack:server]\nmaster_index = 255\n2 = 2.pack\n2 = 2.server.pack\n7 = 7.pack\n"
        "12 = 12.pack\n");
    put("layout/2.pack", "9 = npc @ npc.compack\n");
    put("layout/2.server.pack", "npc @ npc.server.compack\n");
    put("layout/npc.compack", "0=hans\n70000=far\n70001=new_one\n");
    put("layout/npc.server.compack", "70002=boss\n");
    put("layout/7.pack", "0 = single\n70000 = big_group\nmulti\n");
    put("layout/12.pack", "scripts/a\n");

    /* The file source's tree. */
    mkdirs("src/2/npc");
    mkdirs("src/7/multi");
    mkdirs("src/12/scripts");
    for( int i = 0; i < CONTENT_COUNT; i++ )
    {
        const struct content* c = &g_content[i];

        if( c->record )
            snprintf(rel, sizeof(rel), "src/%u/%s/%s", c->index, c->group, c->record);
        else if( strcmp(c->group, "multi") == 0 )
            snprintf(rel, sizeof(rel), "src/%u/%s/%u", c->index, c->group, c->file);
        else
            snprintf(rel, sizeof(rel), "src/%u/%s", c->index, c->group);
        put_bytes(rel, c->data, c->size);
    }
}

static int
load_layout(struct RSCache_PackRevConfig* config)
{
    struct RSCache_PackRevLoadOptions options;
    struct RSCache_PackRevError err;
    char path[1024];

    memset(&options, 0, sizeof(options));
    path_of(path, sizeof(path), "layout/pack_revconfig.ini");
    if( RSCache_PackRevLoad(path, &options, config, &err) != RSCACHE_PACKREV_OK )
    {
        printf("    %s\n", err.message);
        return 0;
    }
    return 1;
}

/* Index 2 named, sized and digested; 7's table stored plain; 12 protocol 6. */
struct formats
{
    uint32_t index;
    int protocol;
};

static void
index_format(
    void* ctx,
    const struct RSCache_PackRevConfig* config,
    int output,
    const struct RSCache_PackRevIndex* index,
    struct RSCache_PackIndexFormat* format)
{
    const struct formats* override = ctx;

    (void)config;
    (void)output;
    if( index->id == 2 )
    {
        format->named = 1;
        format->sizes = 1;
        format->whirlpool = 1;
        format->version = 44;
    }
    if( index->id == 7 )
        format->compression = RSCACHE_ARCHIVE_COMPRESSION_NONE;
    if( index->id == 12 )
        format->protocol = 6;
    if( override && override->index == index->id )
        format->protocol = override->protocol;
}

/* ---- the in-memory source ------------------------------------------------ */

struct mem_source
{
    /* Change what the builder's defaults would say. */
    int knobs;
    /* Fail on this file id of this group, if set. */
    const char* fail_group;
    int opens;
    int closes;
    int open_now;
};

static const uint32_t k_multi_ids[] = { 0, 3, 65537 };

static int
mem_open(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    struct RSCache_PackGroupFormat* format,
    struct RSCache_PackRevError* err)
{
    struct mem_source* self = ctx;

    (void)err;
    self->opens++;
    self->open_now = 1;
    /* A group that is not a type has one file, id 0, unless the source says
     * otherwise: this one has three. */
    if( strcmp(ref->group->name, "multi") == 0 )
    {
        format->file_ids = k_multi_ids;
        format->file_count = 3;
    }
    if( self->knobs )
    {
        if( strcmp(ref->group->name, "multi") == 0 )
            format->version = 5;
        if( strcmp(ref->group->name, "big_group") == 0 )
            format->compression = RSCACHE_ARCHIVE_COMPRESSION_NONE;
        if( strcmp(ref->group->name, "single") == 0 )
        {
            format->compression = RSCACHE_ARCHIVE_COMPRESSION_BZIP2;
            format->version = 0xBEEF;
        }
        if( strcmp(ref->group->name, "npc") == 0 )
            format->name_hash = 12345;
    }
    return 1;
}

static int
mem_file(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    uint32_t file_id,
    const struct RSCache_PackRevRecord* record,
    const uint8_t** data,
    uint32_t* size,
    struct RSCache_PackRevError* err)
{
    struct mem_source* self = ctx;

    if( !self->open_now )
        abort();
    if( self->fail_group && strcmp(self->fail_group, ref->group->name) == 0 )
    {
        snprintf(err->message, sizeof(err->message), "mem: no bytes for %s", ref->group->name);
        return 0;
    }
    for( int i = 0; i < CONTENT_COUNT; i++ )
    {
        const struct content* c = &g_content[i];

        if( c->index != ref->index->id || strcmp(c->group, ref->group->name) != 0 )
            continue;
        if( record ? (c->record && strcmp(c->record, record->name) == 0) : c->file == file_id )
        {
            *data = c->data;
            *size = c->size;
            return 1;
        }
    }
    return 0;
}

static void
mem_close(
    void* ctx,
    const struct RSCache_PackBuildRef* ref)
{
    struct mem_source* self = ctx;

    (void)ref;
    self->closes++;
    self->open_now = 0;
}

/* ---- reading a built cache back ------------------------------------------ */

static const struct content*
content_of(
    uint32_t index,
    const char* group,
    uint32_t file)
{
    for( int i = 0; i < CONTENT_COUNT; i++ )
    {
        const struct content* c = &g_content[i];

        if( c->index == index && strcmp(c->group, group) == 0 && c->file == file )
            return c;
    }
    return NULL;
}

static int
has_file(
    const char* dir,
    const char* name)
{
    char path[1200];
    struct stat info;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return stat(path, &info) == 0;
}

/* Every group `output` holds, byte for byte, with its reference-table entry;
 * the master index the build returned. `trailer` bytes follow each group. */
static void
verify_cache(
    const char* dir,
    uint32_t output_bit,
    int trailer,
    int knobs,
    uint32_t master_crc)
{
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    uint8_t* master;
    size_t master_size = 0;
    uint32_t crc = 0;
    char err[512] = "";
    int groups_checked = 0;

    RSCACHE_CHECK(disk != NULL);
    if( !disk )
        return;
    for( int g = 0; g < GROUP_COUNT; g++ )
    {
        uint32_t index = g_groups[g].index;
        uint32_t id = g_groups[g].id;
        const char* name = g_groups[g].name;
        const struct RSCache_ReferenceTable* table = disk->tables[index];
        struct RSCache_Dat2DiskArchive* raw;
        struct RSCache_Dat2DiskArchive* archive;
        int want_files = 0;
        int count;

        for( int i = 0; i < CONTENT_COUNT; i++ )
        {
            if( g_content[i].index == index && strcmp(g_content[i].group, name) == 0 &&
                (g_content[i].outputs & output_bit) )
            {
                want_files++;
            }
        }
        if( want_files == 0 )
        {
            /* The output does not hold the group; maybe not the index. */
            RSCACHE_CHECK(!table || (int)id >= table->archive_count ||
                          !RSCache_ReferenceTableHasArchive(table, (int)id));
            continue;
        }
        RSCACHE_CHECK(table != NULL);
        if( !table )
            continue;
        RSCACHE_CHECK(RSCache_ReferenceTableHasArchive(table, (int)id));
        count = RSCache_ReferenceTableChildCount(table, (int)id);
        RSCACHE_CHECK_EQ(count, want_files);
        if( count != want_files )
            continue;

        /* The CRC covers the container, never the trailer. */
        raw = RSCache_Dat2DiskArchiveNewLoadRaw(disk, (int)index, (int)id);
        RSCACHE_CHECK(raw != NULL);
        if( raw )
        {
            uint32_t version = (uint32_t)RSCache_ReferenceTableVersion(table, (int)id);
            int container = raw->data_size - trailer;

            RSCACHE_CHECK((uint32_t)RSCache_ReferenceTableCrc(table, (int)id) ==
                          RSCache_Crc32Buffer((const uint8_t*)raw->data, (size_t)container));
            {
                size_t length = 0;

                RSCACHE_CHECK(RSCache_ArchiveRawContainerLength(
                    (const uint8_t*)raw->data, (size_t)raw->data_size, &length));
                RSCACHE_CHECK_EQ((int)length, container);
            }
            if( trailer == 4 )
                RSCACHE_CHECK(((uint32_t)(uint8_t)raw->data[container] << 24 |
                               (uint32_t)(uint8_t)raw->data[container + 1] << 16 |
                               (uint32_t)(uint8_t)raw->data[container + 2] << 8 |
                               (uint8_t)raw->data[container + 3]) == version);
            if( knobs && strcmp(name, "single") == 0 )
            {
                RSCACHE_CHECK_EQ(version, 0xBEEF);
                RSCACHE_CHECK_EQ((uint8_t)raw->data[0], RSCACHE_ARCHIVE_COMPRESSION_BZIP2);
            }
            else if( knobs && strcmp(name, "multi") == 0 )
                RSCACHE_CHECK_EQ(version, 5);
            else
                RSCACHE_CHECK_EQ(version, 0);
            if( strcmp(name, "big_group") == 0 )
                RSCACHE_CHECK_EQ((uint8_t)raw->data[0], knobs ? RSCACHE_ARCHIVE_COMPRESSION_NONE
                                                               : RSCACHE_ARCHIVE_COMPRESSION_GZIP);
            if( index == 2 )
            {
                uint8_t digest[RSCACHE_WHIRLPOOL_DIGEST_SIZE];
                const unsigned char* stored = RSCache_ReferenceTableWhirlpool(table, (int)id);

                RSCache_Whirlpool((const uint8_t*)raw->data, (size_t)container, digest);
                RSCACHE_CHECK(stored && memcmp(stored, digest, sizeof(digest)) == 0);
                RSCACHE_CHECK_EQ(RSCache_ReferenceTableCompressed(table, (int)id), container);
                RSCACHE_CHECK(RSCache_ReferenceTableUncompressed(table, (int)id) > 0);
            }
            RSCache_Dat2DiskArchiveFree(raw);
        }

        archive = RSCache_Dat2DiskArchiveNewLoad(disk, (int)index, (int)id);
        RSCACHE_CHECK(archive != NULL);
        if( !archive )
            continue;
        if( count == 1 )
        {
            uint32_t file = (uint32_t)RSCache_ReferenceTableChildId(table, (int)id, 0);
            const struct content* c = content_of(index, name, file);

            RSCACHE_CHECK(c != NULL);
            RSCACHE_CHECK(c && archive->data_size == (int)c->size);
            if( c && archive->data_size == (int)c->size )
                RSCACHE_CHECK(memcmp(archive->data, c->data, c->size) == 0);
        }
        else
        {
            struct RSCache_FileList* files =
                RSCache_FileListNewFromDecode(archive->data, archive->data_size, count);

            RSCACHE_CHECK(files != NULL);
            for( int f = 0; files && f < count; f++ )
            {
                uint32_t file = (uint32_t)RSCache_ReferenceTableChildId(table, (int)id, f);
                const struct content* c = content_of(index, name, file);

                if( f > 0 )
                    RSCACHE_CHECK((uint32_t)RSCache_ReferenceTableChildId(table, (int)id, f - 1) <
                                  file);
                RSCACHE_CHECK(c != NULL && (c->outputs & output_bit));
                RSCACHE_CHECK(c && files->file_sizes[f] == (int)c->size);
                if( c && files->file_sizes[f] == (int)c->size )
                    RSCACHE_CHECK(c->size == 0 || memcmp(files->files[f], c->data, c->size) == 0);
                if( index == 2 && c )
                    RSCACHE_CHECK_EQ(RSCache_ReferenceTableChildNameHash(table, (int)id, f),
                                     name_hash(c->record));
            }
            RSCache_FileListFree(files);
        }
        if( index == 2 )
            RSCACHE_CHECK_EQ(RSCache_ReferenceTableIdentifier(table, (int)id),
                             knobs ? 12345 : name_hash(name));
        RSCache_Dat2DiskArchiveFree(archive);
        groups_checked++;
    }
    RSCACHE_CHECK_EQ(groups_checked, output_bit == 1 ? 4 : 5);
    RSCACHE_CHECK(disk->tables[2] && disk->tables[2]->format == 7 && disk->tables[2]->version == 44);
    RSCACHE_CHECK(disk->tables[7] && disk->tables[7]->format == 7 && disk->tables[7]->version == 1);
    if( output_bit == 2 )
        RSCACHE_CHECK(disk->tables[12] && disk->tables[12]->format == 6);
    else
        RSCACHE_CHECK(!has_file(dir, "main_file_cache.idx12"));

    master = RSCache_MasterIndexBuild(disk, &master_size, &crc, err, sizeof(err));
    RSCACHE_CHECK(master != NULL);
    if( master )
    {
        /* Entries 0..7 for the client, 0..12 for the server. */
        RSCACHE_CHECK_EQ(master_size, 5 + 8 * (output_bit == 1 ? 8 : 13));
        RSCACHE_CHECK(crc == master_crc);
    }
    else
        printf("    %s\n", err);
    RSCache_MasterIndexFree(master);
    RSCache_Dat2DiskFree(disk);
}

static int
build(
    const struct RSCache_PackRevConfig* config,
    const char* output,
    const struct RSCache_PackSource* source,
    const char* rel,
    const struct formats* override,
    int trailer,
    uint32_t* crc,
    struct RSCache_PackRevError* err)
{
    struct RSCache_PackBuildOptions options;
    char dir[1024];

    memset(&options, 0, sizeof(options));
    options.ctx = (void*)override;
    options.index_format = index_format;
    options.trailer = trailer;
    mkdirs(rel);
    path_of(dir, sizeof(dir), rel);
    return RSCache_PackBuild(config, output, source, dir, &options, crc, err);
}

static void
test_file_source(const struct RSCache_PackRevConfig* config)
{
    struct RSCache_PackSource* source;
    struct RSCache_PackRevError err;
    uint32_t client_crc = 0;
    uint32_t server_crc = 0;
    char dir[1024];
    char root[1024];
    int ok;

    RSCACHE_TEST_GROUP("file source: each output's cache, read back byte for byte");
    path_of(root, sizeof(root), "src");
    source = RSCache_PackFileSourceNew(root);
    ok = build(config, "client", source, "out/client", NULL, 0, &client_crc, &err);
    RSCACHE_CHECK(ok);
    if( !ok )
        printf("    %s\n", err.message);
    path_of(dir, sizeof(dir), "out/client");
    verify_cache(dir, 1, 0, 0, client_crc);

    ok = build(config, "server", source, "out/server", NULL, 0, &server_crc, &err);
    RSCACHE_CHECK(ok);
    if( !ok )
        printf("    %s\n", err.message);
    path_of(dir, sizeof(dir), "out/server");
    verify_cache(dir, 2, 0, 0, server_crc);
    RSCACHE_CHECK(client_crc != server_crc);

    RSCACHE_TEST_GROUP("file source: what it cannot find is an error naming the path");
    {
        char from[1024];
        char to[1024];

        path_of(from, sizeof(from), "src/2/npc/hans");
        path_of(to, sizeof(to), "src/2/npc/hans.away");
        rename(from, to);
        ok = build(config, "client", source, "out/missing", NULL, 0, &client_crc, &err);
        RSCACHE_CHECK(!ok);
        RSCACHE_CHECK(ends_with(err.file, "/src/2/npc/hans") && strstr(err.message, "cannot read"));
        rename(to, from);
    }
    put("src/7/multi/three", "x");
    ok = build(config, "client", source, "out/badname", NULL, 0, &client_crc, &err);
    RSCACHE_CHECK(!ok);
    RSCACHE_CHECK(strstr(err.message, "'three' is not a file id") != NULL);
    path_of(dir, sizeof(dir), "src/7/multi/three");
    unlink(dir);
    RSCache_PackFileSourceFree(source);
    RSCache_PackFileSourceFree(NULL);
}

static void
test_memory_source(const struct RSCache_PackRevConfig* config)
{
    struct mem_source mem;
    struct RSCache_PackSource source;
    struct RSCache_PackRevError err;
    uint32_t file_crc = 0;
    uint32_t crc = 0;
    char dir[1024];
    int ok;

    RSCACHE_TEST_GROUP("memory source: the same cache, a trailer the CRC does not cover");
    memset(&mem, 0, sizeof(mem));
    memset(&source, 0, sizeof(source));
    source.ctx = &mem;
    source.open_group = mem_open;
    source.file = mem_file;
    source.close_group = mem_close;
    ok = build(config, "server", &source, "out/mem", NULL, 4, &crc, &err);
    RSCACHE_CHECK(ok);
    if( !ok )
        printf("    %s\n", err.message);
    RSCACHE_CHECK_EQ(mem.opens, 5);
    RSCACHE_CHECK_EQ(mem.closes, 5);
    path_of(dir, sizeof(dir), "out/mem");
    verify_cache(dir, 2, 4, 0, crc);
    /* The file-backed build of the same output, without a trailer, agrees. */
    {
        struct RSCache_Dat2Disk* disk;

        path_of(dir, sizeof(dir), "out/server");
        disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
        if( disk )
        {
            char text[256];
            size_t size = 0;
            uint8_t* master = RSCache_MasterIndexBuild(disk, &size, &file_crc, text, sizeof(text));

            RSCache_MasterIndexFree(master);
            RSCache_Dat2DiskFree(disk);
        }
        RSCACHE_CHECK(file_crc != 0 && file_crc == crc);
    }

    RSCACHE_TEST_GROUP("memory source: per-group compression, version and name hash");
    memset(&mem, 0, sizeof(mem));
    mem.knobs = 1;
    ok = build(config, "server", &source, "out/knobs", NULL, 2, &crc, &err);
    RSCACHE_CHECK(ok);
    if( !ok )
        printf("    %s\n", err.message);
    path_of(dir, sizeof(dir), "out/knobs");
    verify_cache(dir, 2, 2, 1, crc);
    RSCACHE_CHECK(crc != file_crc);

    RSCACHE_TEST_GROUP("build errors: said, with every opened group closed");
    memset(&mem, 0, sizeof(mem));
    mem.fail_group = "big_group";
    ok = build(config, "server", &source, "out/fail", NULL, 0, &crc, &err);
    RSCACHE_CHECK(!ok);
    RSCACHE_CHECK_STR_EQ(err.message, "mem: no bytes for big_group");
    RSCACHE_CHECK(mem.opens == mem.closes && mem.opens > 0);

    memset(&mem, 0, sizeof(mem));
    ok = build(config, "server", &source, "out/mem", NULL, 0, &crc, &err);
    RSCACHE_CHECK(!ok);
    RSCACHE_CHECK(strstr(err.message, "already holds a cache") != NULL);
    RSCACHE_CHECK_EQ(mem.opens, 0);

    ok = build(config, "web", &source, "out/web", NULL, 0, &crc, &err);
    RSCACHE_CHECK(!ok);
    RSCACHE_CHECK(strstr(err.message, "no output named web") != NULL);

    {
        static const struct formats groups6 = { 7, 6 };
        static const struct formats files6 = { 2, 6 };
        static const struct formats bad = { 2, 4 };

        ok = build(config, "server", &source, "out/p6g", &groups6, 0, &crc, &err);
        RSCACHE_CHECK(!ok);
        RSCACHE_CHECK(strstr(err.message, "group big_group of index 7: id 70000 needs "
                                          "reference-table protocol 7") != NULL);
        ok = build(config, "server", &source, "out/p6f", &files6, 0, &crc, &err);
        RSCACHE_CHECK(!ok);
        RSCACHE_CHECK(strstr(err.message, "file id 70000 needs reference-table protocol 7") != NULL);
        ok = build(config, "server", &source, "out/p4", &bad, 0, &crc, &err);
        RSCACHE_CHECK(!ok);
        RSCACHE_CHECK(strstr(err.message, "protocol 4 (want 5, 6 or 7)") != NULL);
    }
}

/* ---- groups supplied whole ------------------------------------------------ */

/* The memory source, with two groups handed over as stored containers: the
 * npc type (index 2: named, sized, digested) without a trailer, and `single`
 * (index 7) with a 2-byte one the build must keep, not add to. */
struct whole_source
{
    struct mem_source mem;
    /* 0: as above; 1: not a container; 2: 3 bytes after it; 3: refuse. */
    int fault;
    uint8_t npc[512];
    uint32_t npc_size;
    uint8_t single[512];
    uint32_t single_size;
    int asked_files_of_whole;
};

static uint32_t
encode_container(
    uint8_t* out,
    uint32_t capacity,
    const char* text,
    int compression)
{
    return RSCache_ArchiveEncode(out, capacity, (const uint8_t*)text, (uint32_t)strlen(text),
                                 compression, NULL);
}

static int
whole_group(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    const struct RSCache_PackGroupFormat* format,
    struct RSCache_PackWhole* whole,
    struct RSCache_PackRevError* err)
{
    struct whole_source* self = ctx;

    (void)format;
    if( strcmp(ref->group->name, "npc") == 0 )
    {
        if( self->fault == 3 )
        {
            snprintf(err->message, sizeof(err->message), "whole: refused %s", ref->group->name);
            return 0;
        }
        whole->data = self->npc;
        whole->size = self->npc_size;
        whole->payload_size = 999;
        if( self->fault == 1 )
            whole->size = 3;
        if( self->fault == 2 )
            whole->size = self->npc_size + 3;
    }
    if( strcmp(ref->group->name, "single") == 0 )
    {
        whole->data = self->single;
        whole->size = self->single_size;
        whole->payload_size = 7;
    }
    return 1;
}

static int
whole_file(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    uint32_t file_id,
    const struct RSCache_PackRevRecord* record,
    const uint8_t** data,
    uint32_t* size,
    struct RSCache_PackRevError* err)
{
    struct whole_source* self = ctx;

    if( strcmp(ref->group->name, "npc") == 0 || strcmp(ref->group->name, "single") == 0 )
        self->asked_files_of_whole++;
    return mem_file(&self->mem, ref, file_id, record, data, size, err);
}

static int
whole_open(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    struct RSCache_PackGroupFormat* format,
    struct RSCache_PackRevError* err)
{
    struct whole_source* self = ctx;

    if( strcmp(ref->group->name, "single") == 0 )
        format->version = 0x1234;
    return mem_open(&self->mem, ref, format, err);
}

static void
whole_close(
    void* ctx,
    const struct RSCache_PackBuildRef* ref)
{
    struct whole_source* self = ctx;

    mem_close(&self->mem, ref);
}

static void
test_whole_source(const struct RSCache_PackRevConfig* config)
{
    static struct whole_source whole;
    struct RSCache_PackSource source;
    struct RSCache_PackRevError err;
    struct RSCache_Dat2Disk* disk;
    uint32_t crc = 0;
    char dir[1024];
    int ok;

    RSCACHE_TEST_GROUP("whole groups: written as given, CRC over the container only");
    memset(&whole, 0, sizeof(whole));
    whole.npc_size = encode_container(whole.npc, sizeof(whole.npc), "the npc group, whole",
                                      RSCACHE_ARCHIVE_COMPRESSION_GZIP);
    whole.single_size = encode_container(whole.single, sizeof(whole.single), "carried",
                                         RSCACHE_ARCHIVE_COMPRESSION_NONE);
    RSCACHE_CHECK(whole.npc_size > 9 && whole.single_size == 12);
    whole.single[whole.single_size] = 0x12;
    whole.single[whole.single_size + 1] = 0x34;
    whole.single_size += 2;

    memset(&source, 0, sizeof(source));
    source.ctx = &whole;
    source.open_group = whole_open;
    source.group = whole_group;
    source.file = whole_file;
    source.close_group = whole_close;
    ok = build(config, "client", &source, "out/whole", NULL, 0, &crc, &err);
    RSCACHE_CHECK(ok);
    if( !ok )
        printf("    %s\n", err.message);
    RSCACHE_CHECK_EQ(whole.asked_files_of_whole, 0);
    RSCACHE_CHECK_EQ(whole.mem.opens, 4);
    RSCACHE_CHECK_EQ(whole.mem.closes, 4);

    path_of(dir, sizeof(dir), "out/whole");
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    RSCACHE_CHECK(disk != NULL);
    if( disk )
    {
        const struct RSCache_ReferenceTable* configs = disk->tables[2];
        const struct RSCache_ReferenceTable* models = disk->tables[7];
        struct RSCache_Dat2DiskArchive* raw = RSCache_Dat2DiskArchiveNewLoadRaw(disk, 2, 9);
        uint8_t digest[RSCACHE_WHIRLPOOL_DIGEST_SIZE];
        uint32_t master_crc = 0;
        char text[256];
        size_t size = 0;
        uint8_t* master;

        /* The npc group: its bytes, the layout's records as its files, the
         * sizes the source stated and a digest of what was written. */
        RSCACHE_CHECK(raw && raw->data_size == (int)whole.npc_size &&
                      memcmp(raw->data, whole.npc, whole.npc_size) == 0);
        RSCACHE_CHECK(configs && (uint32_t)RSCache_ReferenceTableCrc(configs, 9) ==
                                     RSCache_Crc32Buffer(whole.npc, whole.npc_size));
        RSCACHE_CHECK(configs && RSCache_ReferenceTableChildCount(configs, 9) == 3);
        RSCACHE_CHECK(configs && RSCache_ReferenceTableChildId(configs, 9, 2) == 70001);
        RSCACHE_CHECK(configs && RSCache_ReferenceTableCompressed(configs, 9) == (int)whole.npc_size);
        RSCACHE_CHECK(configs && RSCache_ReferenceTableUncompressed(configs, 9) == 999);
        RSCache_Whirlpool(whole.npc, whole.npc_size, digest);
        RSCACHE_CHECK(configs && memcmp(RSCache_ReferenceTableWhirlpool(configs, 9), digest,
                                        sizeof(digest)) == 0);
        RSCACHE_CHECK(configs && RSCache_ReferenceTableIdentifier(configs, 9) == name_hash("npc"));
        RSCache_Dat2DiskArchiveFree(raw);

        /* `single`: the trailer is the source's, kept; the CRC stops before it. */
        raw = RSCache_Dat2DiskArchiveNewLoadRaw(disk, 7, 0);
        RSCACHE_CHECK(raw && raw->data_size == (int)whole.single_size &&
                      memcmp(raw->data, whole.single, whole.single_size) == 0);
        RSCACHE_CHECK(models && (uint32_t)RSCache_ReferenceTableCrc(models, 0) ==
                                    RSCache_Crc32Buffer(whole.single, whole.single_size - 2));
        RSCACHE_CHECK(models && RSCache_ReferenceTableVersion(models, 0) == 0x1234);
        RSCache_Dat2DiskArchiveFree(raw);
        {
            struct RSCache_Dat2DiskArchive* archive = RSCache_Dat2DiskArchiveNewLoad(disk, 7, 0);

            RSCACHE_CHECK(archive && archive->data_size == 7 &&
                          memcmp(archive->data, "carried", 7) == 0);
            RSCache_Dat2DiskArchiveFree(archive);
        }
        /* A group the source builds from files beside them is unchanged. */
        raw = RSCache_Dat2DiskArchiveNewLoad(disk, 7, 70000);
        RSCACHE_CHECK(raw && raw->data_size == (int)sizeof(g_big) &&
                      memcmp(raw->data, g_big, sizeof(g_big)) == 0);
        RSCache_Dat2DiskArchiveFree(raw);

        master = RSCache_MasterIndexBuild(disk, &size, &master_crc, text, sizeof(text));
        RSCACHE_CHECK(master && master_crc == crc);
        RSCache_MasterIndexFree(master);
        RSCache_Dat2DiskFree(disk);
    }

    RSCACHE_TEST_GROUP("whole groups: what is not a container is an error, nothing left open");
    whole.mem.opens = whole.mem.closes = 0;
    whole.fault = 1;
    ok = build(config, "client", &source, "out/whole_bad", NULL, 0, &crc, &err);
    RSCACHE_CHECK(!ok);
    RSCACHE_CHECK(strstr(err.message, "index 2 group 9 (npc) of client: the whole group is not "
                                      "a container") != NULL);
    RSCACHE_CHECK(whole.mem.opens == whole.mem.closes && whole.mem.opens > 0);
    whole.fault = 2;
    ok = build(config, "client", &source, "out/whole_tail", NULL, 0, &crc, &err);
    RSCACHE_CHECK(!ok);
    RSCACHE_CHECK(strstr(err.message, "3 byte(s) after the container") != NULL);
    whole.fault = 3;
    ok = build(config, "client", &source, "out/whole_refused", NULL, 0, &crc, &err);
    RSCACHE_CHECK(!ok);
    RSCACHE_CHECK_STR_EQ(err.message, "whole: refused npc");
    RSCACHE_CHECK(whole.mem.opens == whole.mem.closes);
}

int
main(void)
{
    const char* tmp = getenv("TMPDIR");
    struct RSCache_PackRevConfig config;

    snprintf(g_dir, sizeof(g_dir), "%s/test_packbuild.%d", tmp && tmp[0] ? tmp : "/tmp",
             (int)getpid());
    mkdir(g_dir, 0755);

    write_layout();
    RSCACHE_TEST_GROUP("layout: the ids the builder will write");
    RSCACHE_CHECK(load_layout(&config));
    {
        const struct RSCache_PackRevType* npc = RSCache_PackRevTypeNamed(&config, "npc");
        const struct RSCache_PackRevIndex* models = RSCache_PackRevIndexFind(&config, 7);

        RSCACHE_CHECK(npc && RSCache_PackRevRecordNamed(npc, "new_one")->id == 70001);
        RSCACHE_CHECK(npc && RSCache_PackRevRecordNamed(npc, "boss")->id == 70002);
        RSCACHE_CHECK(models && RSCache_PackRevGroupNamed(models, "multi")->id == 70001);
    }
    test_file_source(&config);
    test_memory_source(&config);
    test_whole_source(&config);
    RSCache_PackRevFree(&config);

    {
        char command[700];

        snprintf(command, sizeof(command), "rm -rf '%s'", g_dir);
        if( system(command) != 0 )
            printf("    could not remove %s\n", g_dir);
    }
    return rscache_test_report("packbuild");
}
