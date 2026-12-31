#include "rscache_packbuild.h"
#include "rscache_alloc.h"

#include "archive.h"
#include "checksum.h"
#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* An idx file is an array by group id: past this the file, and the reference
 * table's per-id arrays, stop being a sensible size. */
#define PB_MAX_GROUP_ID 0x00FFFFFFu
#define PB_MAX_FILE_ID 0x7FFFFFFFu

static int
pb_fail(
    struct RSCache_PackRevError* err,
    const char* file,
    const char* format,
    ...)
{
    char text[1536];
    va_list args;

    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    snprintf(err->file, sizeof(err->file), "%s", file ? file : "");
    err->line = 0;
    if( file )
        snprintf(err->message, sizeof(err->message), "%s: %s", file, text);
    else
        snprintf(err->message, sizeof(err->message), "%s", text);
    return 0;
}

static int32_t
pb_name_hash(const char* name)
{
    /* RSCache_ArchiveNameHashDat2 takes a mutable pointer it does not write. */
    return (int32_t)RSCache_ArchiveNameHashDat2((char*)(uintptr_t)name);
}

/* `size` bytes of container, then the version trailer the options ask for. */
static int
pb_write_container(
    const char* out_dir,
    int index,
    int group,
    const uint8_t* container,
    uint32_t size,
    uint32_t version,
    int trailer)
{
    uint8_t* stored = RSCACHE_MALLOC((size_t)size + 4);
    int rc;

    assert(stored);
    memcpy(stored, container, size);
    if( trailer == 4 )
    {
        stored[size] = (uint8_t)(version >> 24);
        stored[size + 1] = (uint8_t)(version >> 16);
        stored[size + 2] = (uint8_t)(version >> 8);
        stored[size + 3] = (uint8_t)version;
    }
    else if( trailer == 2 )
    {
        stored[size] = (uint8_t)(version >> 8);
        stored[size + 1] = (uint8_t)version;
    }
    rc = RSCache_Dat2DiskWriteArchive(out_dir, index, group, stored, (int)size + trailer);
    RSCACHE_FREE(stored);
    return rc == 0;
}

/* Frame `data` as a container: an allocation, its size in `*out_size`. */
static uint8_t* (*g_encode_hook)(void* user, const uint8_t* data, uint32_t size, int compression,
                                 uint32_t* out_size);
static void* g_encode_user;

void
RSCache_PackBuildEncodeHook(
    uint8_t* (*hook)(void* user, const uint8_t* data, uint32_t size, int compression,
                     uint32_t* out_size),
    void* user)
{
    g_encode_hook = hook;
    g_encode_user = user;
}

static uint8_t*
pb_encode_container(
    const uint8_t* data,
    uint32_t size,
    int compression,
    uint32_t* out_size)
{
    uint32_t bound;
    uint8_t* container;

    if( g_encode_hook )
        return g_encode_hook(g_encode_user, data, size, compression, out_size);
    bound = RSCache_ArchiveEncodeBound(size, compression);
    container = RSCACHE_MALLOC((size_t)bound + 1);

    assert(container);
    *out_size = RSCache_ArchiveEncode(container, bound, data, size, compression, NULL);
    if( *out_size == 0 )
    {
        RSCACHE_FREE(container);
        return NULL;
    }
    return container;
}

/* The length of the container at the start of `data` (its header says it),
 * or 0 when `data` is not one. Any bytes after it are a version trailer. */
static uint32_t
pb_container_length(
    const uint8_t* data,
    uint32_t size)
{
    uint32_t body;
    uint64_t total;

    if( size < 5 )
        return 0;
    if( data[0] != RSCACHE_ARCHIVE_COMPRESSION_NONE &&
        data[0] != RSCACHE_ARCHIVE_COMPRESSION_BZIP2 &&
        data[0] != RSCACHE_ARCHIVE_COMPRESSION_GZIP )
        return 0;
    body = ((uint32_t)data[1] << 24) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 8) |
           (uint32_t)data[4];
    total = 5u + (uint64_t)body + (data[0] == RSCACHE_ARCHIVE_COMPRESSION_NONE ? 0u : 4u);
    if( total > size )
        return 0;
    return (uint32_t)total;
}

static void
pb_index_defaults(struct RSCache_PackIndexFormat* format)
{
    memset(format, 0, sizeof(*format));
    format->protocol = 7;
    format->version = 1;
    format->compression = RSCACHE_ARCHIVE_COMPRESSION_GZIP;
}

/* One group: ask the source, encode, write, and enter it in `table`. */
static int
pb_build_group(
    const struct RSCache_PackSource* source,
    const struct RSCache_PackBuildRef* ref,
    const struct RSCache_PackIndexFormat* index_format,
    const char* out_dir,
    int trailer,
    struct RSCache_ReferenceTable* table,
    const struct RSCache_ReferenceTable* previous,
    struct RSCache_PackRevError* err)
{
    const struct RSCache_PackRevGroup* group = ref->group;
    const struct RSCache_PackRevType* type = group->type;
    struct RSCache_PackGroupFormat format;
    uint32_t* layout_ids = NULL;
    uint32_t single = 0;
    char** files = NULL;
    int* sizes = NULL;
    uint8_t* payload = NULL;
    uint32_t payload_size = 0;
    uint8_t* container = NULL;
    uint32_t container_size = 0;
    struct RSCache_PackWhole whole;
    uint32_t stored_size = 0;
    const uint8_t* written = NULL;
    char what[700];
    int ok = 1;

    snprintf(what, sizeof(what), "index %u group %u (%s) of %s", ref->index->id, group->id,
             group->name, ref->config->outputs[ref->output].name);
    memset(&format, 0, sizeof(format));
    format.compression = RSCACHE_ARCHIVE_COMPRESSION_GZIP;
    format.name_hash = pb_name_hash(group->name);
    if( type )
    {
        layout_ids = RSCACHE_MALLOC(((size_t)type->record_count + 1) * sizeof(*layout_ids));
        assert(layout_ids);
        for( int i = 0; i < type->record_count; i++ )
        {
            const struct RSCache_PackRevRecord* record = &type->records[type->by_id[i]];

            if( record->outputs & (1u << ref->output) )
                layout_ids[format.file_count++] = record->id;
        }
        format.file_ids = layout_ids;
    }
    else
    {
        format.file_count = 1;
        format.file_ids = &single;
    }
    if( source->open_group && !source->open_group(source->ctx, ref, &format, err) )
    {
        if( !err->message[0] )
            pb_fail(err, NULL, "%s: the source refused it", what);
        ok = 0;
    }

    if( ok && format.file_count < 1 )
        ok = pb_fail(err, NULL, "%s has no files", what);
    if( ok && format.compression != RSCACHE_ARCHIVE_COMPRESSION_NONE &&
        format.compression != RSCACHE_ARCHIVE_COMPRESSION_BZIP2 &&
        format.compression != RSCACHE_ARCHIVE_COMPRESSION_GZIP )
        ok = pb_fail(err, NULL, "%s: compression %d is not one of none, bzip2, gzip", what,
                     format.compression);
    for( int i = 0; ok && i < format.file_count; i++ )
    {
        uint32_t id = format.file_ids[i];

        if( i > 0 && id <= format.file_ids[i - 1] )
            ok = pb_fail(err, NULL, "%s: file ids are not ascending (%u after %u)", what, id,
                         format.file_ids[i - 1]);
        else if( id > PB_MAX_FILE_ID )
            ok = pb_fail(err, NULL, "%s: file id %u is past %u", what, id, PB_MAX_FILE_ID);
        else if( index_format->protocol < 7 && id > 0xFFFF )
            ok = pb_fail(err, NULL, "%s: file id %u needs reference-table protocol 7", what, id);
    }

    memset(&whole, 0, sizeof(whole));
    if( ok && source->group && !source->group(source->ctx, ref, &format, &whole, err) )
    {
        if( !err->message[0] )
            pb_fail(err, NULL, "%s: the source refused it", what);
        ok = 0;
    }
    if( ok && whole.data )
    {
        stored_size = pb_container_length(whole.data, whole.size);
        if( stored_size == 0 )
            ok = pb_fail(err, NULL, "%s: the whole group is not a container", what);
        else if( whole.size - stored_size != 0 && whole.size - stored_size != 2 &&
                 whole.size - stored_size != 4 )
            ok = pb_fail(err, NULL, "%s: %u byte(s) after the container (a trailer is 2 or 4)",
                         what, whole.size - stored_size);
        container_size = stored_size;
        payload_size = whole.payload_size;
    }

    if( ok && !whole.data )
    {
        files = RSCACHE_CALLOC((size_t)format.file_count, sizeof(*files));
        sizes = RSCACHE_CALLOC((size_t)format.file_count, sizeof(*sizes));
        assert(files);
        assert(sizes);
    }
    for( int i = 0; ok && !whole.data && i < format.file_count; i++ )
    {
        const struct RSCache_PackRevRecord* record =
            type ? RSCache_PackRevRecordFind(type, format.file_ids[i]) : NULL;
        const uint8_t* data = NULL;
        uint32_t size = 0;

        if( !source->file(source->ctx, ref, format.file_ids[i], record, &data, &size, err) )
        {
            if( !err->message[0] )
                pb_fail(err, NULL, "%s: the source has no file %u", what, format.file_ids[i]);
            ok = 0;
        }
        else if( size > 0x7FFFFFFFu )
            ok = pb_fail(err, NULL, "%s: file %u is too large", what, format.file_ids[i]);
        else
        {
            assert(data || size == 0);
            files[i] = (char*)(uintptr_t)(data ? data : (const uint8_t*)"");
            sizes[i] = (int)size;
        }
    }

    if( ok && whole.data )
    {
        /* As given, trailer and all. */
    }
    else if( ok && format.file_count == 1 )
    {
        /* A one-file group is the file's bytes: no size trailer. */
        payload_size = (uint32_t)sizes[0];
        container = pb_encode_container((const uint8_t*)files[0], payload_size,
                                        format.compression, &container_size);
    }
    else if( ok )
    {
        struct RSCache_FileList list;
        uint32_t bound;

        list.files = files;
        list.file_sizes = sizes;
        list.file_count = format.file_count;
        bound = RSCache_FileListEncodeBound(&list);
        payload = RSCACHE_MALLOC((size_t)bound + 1);
        assert(payload);
        payload_size = RSCache_FileListEncode(&list, payload, bound);
        if( payload_size == 0 )
            ok = pb_fail(err, NULL, "%s: the file list did not encode", what);
        else
            container = pb_encode_container(payload, payload_size, format.compression,
                                            &container_size);
    }
    if( ok && !whole.data && !container )
        ok = pb_fail(err, NULL, "%s: the container did not encode", what);
    /* The previous build's bytes, by CRC and version: not written again. */
    if( ok && previous && RSCache_ReferenceTableHasArchive(previous, (int)group->id) &&
        RSCache_ReferenceTableVersion(previous, (int)group->id) == (int)format.version &&
        RSCache_ReferenceTableCrc(previous, (int)group->id) ==
            (int)RSCache_Crc32Buffer(whole.data ? whole.data : container, container_size) )
        out_dir = NULL;
    if( ok && out_dir && whole.data &&
        RSCache_Dat2DiskWriteArchive(out_dir, (int)ref->index->id, (int)group->id, whole.data,
                                     (int)whole.size) != 0 )
        ok = pb_fail(err, out_dir, "cannot write %s (%s)", what, strerror(errno));
    if( ok && out_dir && !whole.data &&
        !pb_write_container(out_dir, (int)ref->index->id, (int)group->id, container,
                            container_size, format.version, trailer) )
        ok = pb_fail(err, out_dir, "cannot write %s (%s)", what, strerror(errno));
    if( ok && whole.data )
        written = whole.data;
    else
        written = container;

    if( ok )
    {
        struct RSCache_ReferenceTableArchive* archive = &table->archives[group->id];

        RSCache_ReferenceTableSetHasArchive(table, (int)group->id, true);
        archive->crc = (int)RSCache_Crc32Buffer(written, container_size);
        archive->version = (int)format.version;
        archive->children.count = format.file_count;
        archive->children.files =
            RSCACHE_MALLOC((size_t)format.file_count * sizeof(*archive->children.files));
        assert(archive->children.files);
        for( int i = 0; i < format.file_count; i++ )
            archive->children.files[i].id = (int)format.file_ids[i];
        if( index_format->named )
        {
            RSCache_ReferenceTableSetIdentifier(table, (int)group->id, format.name_hash);
            archive->children.name_hashes =
                RSCACHE_MALLOC((size_t)format.file_count * sizeof(*archive->children.name_hashes));
            assert(archive->children.name_hashes);
            for( int i = 0; i < format.file_count; i++ )
            {
                const struct RSCache_PackRevRecord* record =
                    type ? RSCache_PackRevRecordFind(type, format.file_ids[i]) : NULL;

                if( format.file_name_hashes )
                    archive->children.name_hashes[i] = format.file_name_hashes[i];
                else
                    archive->children.name_hashes[i] = record ? pb_name_hash(record->name) : 0;
            }
        }
        if( index_format->sizes )
            RSCache_ReferenceTableSetSizes(table, (int)group->id, (int)container_size,
                                           (int)payload_size);
        if( index_format->whirlpool )
            RSCache_Whirlpool(written, container_size,
                              RSCache_ReferenceTableWhirlpoolSlot(table, (int)group->id));
    }

    if( source->close_group )
        source->close_group(source->ctx, ref);
    RSCACHE_FREE(container);
    RSCACHE_FREE(payload);
    RSCACHE_FREE(files);
    RSCACHE_FREE(sizes);
    RSCACHE_FREE(layout_ids);
    return ok;
}

/* Group `id`'s entry of `previous`, as it stands, into `table`
 * (RSCache_PackSource.inherit). */
static void
pb_inherit_group(
    struct RSCache_ReferenceTable* table,
    const struct RSCache_PackIndexFormat* index_format,
    const struct RSCache_ReferenceTable* previous,
    int id)
{
    struct RSCache_ReferenceTableArchive* archive = &table->archives[id];
    int count = RSCache_ReferenceTableChildCount(previous, id);

    RSCache_ReferenceTableSetHasArchive(table, id, true);
    archive->crc = RSCache_ReferenceTableCrc(previous, id);
    archive->version = RSCache_ReferenceTableVersion(previous, id);
    archive->children.count = count;
    archive->children.files = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(*archive->children.files));
    assert(archive->children.files);
    for( int i = 0; i < count; i++ )
        archive->children.files[i].id = RSCache_ReferenceTableChildId(previous, id, i);
    if( index_format->named )
    {
        RSCache_ReferenceTableSetIdentifier(table, id, RSCache_ReferenceTableIdentifier(previous, id));
        archive->children.name_hashes = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(int));
        assert(archive->children.name_hashes);
        for( int i = 0; i < count; i++ )
            archive->children.name_hashes[i] = RSCache_ReferenceTableChildNameHash(previous, id, i);
    }
    if( index_format->sizes )
        RSCache_ReferenceTableSetSizes(table, id, RSCache_ReferenceTableCompressed(previous, id),
                                       RSCache_ReferenceTableUncompressed(previous, id));
    if( index_format->whirlpool )
    {
        const uint8_t* digest = RSCache_ReferenceTableWhirlpool(previous, id);

        assert(digest);
        memcpy(RSCache_ReferenceTableWhirlpoolSlot(table, id), digest, RSCACHE_WHIRLPOOL_DIGEST_SIZE);
    }
}

/* The reference table into 255/<index>, and the idxN file that says the index
 * exists (an index with no groups still has one). */
static int
pb_write_reference(
    const struct RSCache_ReferenceTable* table,
    const struct RSCache_PackIndexFormat* format,
    const char* out_dir,
    uint32_t index_id,
    struct RSCache_PackRevError* err)
{
    uint32_t bound = RSCache_ReferenceTableEncodeBound(table);
    uint8_t* raw = RSCACHE_MALLOC((size_t)bound + 1);
    uint32_t raw_size;
    uint8_t* container;
    uint32_t container_size = 0;
    char path[1200];
    FILE* sentinel;
    int ok;

    assert(raw);
    raw_size = RSCache_ReferenceTableEncode(table, raw, bound);
    if( raw_size == 0 )
    {
        RSCACHE_FREE(raw);
        return pb_fail(err, NULL, "index %u: the reference table did not encode", index_id);
    }
    container = pb_encode_container(raw, raw_size, format->compression, &container_size);
    RSCACHE_FREE(raw);
    if( !container )
        return pb_fail(err, NULL, "index %u: the reference table container did not encode",
                       index_id);
    ok = RSCache_Dat2DiskWriteArchive(out_dir, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID,
                                      (int)index_id, container, (int)container_size) == 0;
    RSCACHE_FREE(container);
    if( !ok )
        return pb_fail(err, out_dir, "cannot write the reference table of index %u", index_id);
    snprintf(path, sizeof(path), "%s/main_file_cache.idx%u", out_dir, index_id);
    sentinel = fopen(path, "ab");
    if( !sentinel )
        return pb_fail(err, path, "cannot create it (%s)", strerror(errno));
    fclose(sentinel);
    return 1;
}

static int
pb_build_index(
    const struct RSCache_PackRevConfig* config,
    int output,
    const struct RSCache_PackRevIndex* index,
    const struct RSCache_PackSource* source,
    const char* out_dir,
    const struct RSCache_PackBuildOptions* options,
    struct RSCache_PackRevError* err)
{
    struct RSCache_PackIndexFormat format;
    struct RSCache_ReferenceTable* table;
    uint32_t bit = 1u << output;
    int count = 0;
    int64_t highest = -1;
    int ok = 1;

    pb_index_defaults(&format);
    if( options->index_format )
        options->index_format(options->ctx, config, output, index, &format);
    if( format.skip )
        return 1;
    /* 5 is 6 without the table's version (OldSchool's launch caches). */
    if( format.protocol < 5 || format.protocol > 7 )
        return pb_fail(err, NULL, "index %u: reference-table protocol %d (want 5, 6 or 7)",
                       index->id, format.protocol);
    if( index->id >= RSCACHE_DAT2_DISK_TABLE_CAPACITY )
        return pb_fail(err, NULL, "index %u: rscache reads indexes 0..%d", index->id,
                       RSCACHE_DAT2_DISK_TABLE_CAPACITY - 1);
    for( int i = 0; i < index->group_count; i++ )
    {
        const struct RSCache_PackRevGroup* group = &index->groups[i];

        if( !(group->outputs & bit) )
            continue;
        if( group->id > PB_MAX_GROUP_ID )
            return pb_fail(err, group->pack, "group %s of index %u: id %u is past %u",
                           group->name, index->id, group->id, PB_MAX_GROUP_ID);
        if( format.protocol < 7 && group->id > 0xFFFF )
            return pb_fail(err, group->pack,
                           "group %s of index %u: id %u needs reference-table protocol 7",
                           group->name, index->id, group->id);
        count++;
        if( (int64_t)group->id > highest )
            highest = group->id;
    }

    table = RSCACHE_CALLOC(1, sizeof(*table));
    assert(table);
    table->format = format.protocol;
    table->version = (int)format.version;
    table->flags = (format.named ? RSCACHE_REFTABLE_FLAG_IDENTIFIERS : 0) |
                   (format.whirlpool ? RSCACHE_REFTABLE_FLAG_WHIRLPOOL : 0) |
                   (format.sizes ? RSCACHE_REFTABLE_FLAG_SIZES : 0);
    table->ids = RSCACHE_MALLOC(((size_t)count + 1) * sizeof(*table->ids));
    table->archive_count = (int)(highest + 1);
    table->archives = RSCACHE_CALLOC((size_t)table->archive_count + 1, sizeof(*table->archives));
    assert(table->ids);
    assert(table->archives);

    const struct RSCache_ReferenceTable* previous =
        options->previous_table ? options->previous_table(options->ctx, index) : NULL;

    for( int i = 0; ok && i < index->group_count; i++ )
    {
        const struct RSCache_PackRevGroup* group = &index->groups[index->by_id[i]];
        struct RSCache_PackBuildRef ref;

        if( !(group->outputs & bit) )
            continue;
        ref.config = config;
        ref.output = output;
        ref.index = index;
        ref.group = group;
        if( source->inherit && previous && RSCache_ReferenceTableHasArchive(previous, (int)group->id) &&
            source->inherit(source->ctx, &ref) )
            pb_inherit_group(table, &format, previous, (int)group->id);
        else
            ok = pb_build_group(source, &ref, &format, out_dir, options->trailer, table, previous, err);
        if( ok )
            table->ids[table->id_count++] = (int)group->id;
    }
    if( ok )
        ok = pb_write_reference(table, &format, out_dir, index->id, err);
    RSCache_ReferenceTableFree(table);
    return ok;
}

int
RSCache_PackBuild(
    const struct RSCache_PackRevConfig* config,
    const char* output_name,
    const struct RSCache_PackSource* source,
    const char* out_dir,
    const struct RSCache_PackBuildOptions* options,
    uint32_t* out_master_crc,
    struct RSCache_PackRevError* err)
{
    struct RSCache_Dat2Disk* disk;
    struct stat info;
    char path[1200];
    char master_err[512] = "";
    uint8_t* master;
    size_t master_size = 0;
    int output;
    int ok = 1;

    assert(config);
    assert(output_name);
    assert(source);
    assert(source->file);
    assert(out_dir);
    assert(options);
    assert(options->trailer == 0 || options->trailer == 2 || options->trailer == 4);
    assert(out_master_crc);
    assert(err);
    memset(err, 0, sizeof(*err));
    *out_master_crc = 0;

    output = RSCache_PackRevOutputNamed(config, output_name);
    if( output < 0 )
        return pb_fail(err, config->path, "no output named %s", output_name);
    if( stat(out_dir, &info) != 0 || !S_ISDIR(info.st_mode) )
        return pb_fail(err, out_dir, "not a directory");
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", out_dir);
    if( stat(path, &info) == 0 )
        return pb_fail(err, out_dir, "already holds a cache: a build writes a fresh one");

    /* The writer keeps handles by directory name; one left from an earlier
     * build of a directory since removed would write into a deleted file. */
    RSCache_Dat2DiskWriteFlush();
    /* Nothing reads the folder until every index is written: no flush per
     * archive (RSCache_Dat2DiskWriteBatch). */
    RSCache_Dat2DiskWriteBatch(1);
    for( int i = 0; ok && i < config->index_count; i++ )
    {
        const struct RSCache_PackRevIndex* index = &config->indexes[i];

        if( index->outputs & (1u << output) )
            ok = pb_build_index(config, output, index, source, out_dir, options, err);
    }
    RSCache_Dat2DiskWriteBatch(0);
    RSCache_Dat2DiskWriteFlush();
    if( !ok )
        return 0;
    /* Every index skipped (RSCache_PackIndexFormat.skip): nothing was
     * written, and there is no master index of this folder to state. */
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", out_dir);
    if( stat(path, &info) != 0 )
        return 1;

    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(out_dir);
    if( !disk )
        return pb_fail(err, out_dir, "the cache just written does not open");
    master = RSCache_MasterIndexBuild(disk, &master_size, out_master_crc, master_err,
                                      sizeof(master_err));
    RSCache_Dat2DiskFree(disk);
    if( !master )
        return pb_fail(err, out_dir, "%s", master_err);
    RSCache_MasterIndexFree(master);
    return 1;
}

/* ---- the file-backed source --------------------------------------------- */

struct pb_file_source
{
    struct RSCache_PackSource source;
    char* root;
    /* The open group: a non-type group stored as a directory, its file ids,
     * and every buffer handed out. */
    int is_directory;
    uint32_t* ids;
    int id_count;
    int id_capacity;
    uint8_t** buffers;
    int buffer_count;
    int buffer_capacity;
};

static int
pb_id_cmp(
    const void* a,
    const void* b)
{
    uint32_t x = *(const uint32_t*)a;
    uint32_t y = *(const uint32_t*)b;

    return x < y ? -1 : x > y ? 1 : 0;
}

static int
pb_decimal(
    const char* text,
    uint32_t* out)
{
    uint64_t value = 0;
    size_t length = strlen(text);

    if( length == 0 || length > 10 )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        if( text[i] < '0' || text[i] > '9' )
            return 0;
        value = value * 10 + (uint64_t)(text[i] - '0');
    }
    if( value > 0xFFFFFFFFull )
        return 0;
    *out = (uint32_t)value;
    return 1;
}

static int
pb_file_open_group(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    struct RSCache_PackGroupFormat* format,
    struct RSCache_PackRevError* err)
{
    struct pb_file_source* self = ctx;
    char path[2048];
    struct stat info;
    DIR* dir;
    struct dirent* entry;

    self->is_directory = 0;
    self->id_count = 0;
    if( ref->group->type )
        return 1; /* the layout names the records */
    snprintf(path, sizeof(path), "%s/%u/%s", self->root, ref->index->id, ref->group->name);
    if( stat(path, &info) != 0 )
        return pb_fail(err, path, "missing (group %s of index %u)", ref->group->name,
                       ref->index->id);
    if( !S_ISDIR(info.st_mode) )
        return 1; /* one file, id 0 */
    self->is_directory = 1;
    dir = opendir(path);
    if( !dir )
        return pb_fail(err, path, "cannot list it (%s)", strerror(errno));
    while( (entry = readdir(dir)) != NULL )
    {
        uint32_t id;

        if( entry->d_name[0] == '.' )
            continue;
        if( !pb_decimal(entry->d_name, &id) )
        {
            /* The entry lives in the DIR: say it before closing. */
            pb_fail(err, path, "'%s' is not a file id: a group directory holds files named by "
                               "decimal id",
                    entry->d_name);
            closedir(dir);
            return 0;
        }
        if( self->id_count == self->id_capacity )
        {
            self->id_capacity = self->id_capacity ? self->id_capacity * 2 : 16;
            self->ids = RSCACHE_REALLOC(self->ids, (size_t)self->id_capacity * sizeof(*self->ids));
            assert(self->ids);
        }
        self->ids[self->id_count++] = id;
    }
    closedir(dir);
    if( self->id_count == 0 )
        return pb_fail(err, path, "an empty group directory");
    qsort(self->ids, (size_t)self->id_count, sizeof(*self->ids), pb_id_cmp);
    format->file_ids = self->ids;
    format->file_count = self->id_count;
    return 1;
}

static int
pb_file_file(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    uint32_t file_id,
    const struct RSCache_PackRevRecord* record,
    const uint8_t** data,
    uint32_t* size,
    struct RSCache_PackRevError* err)
{
    struct pb_file_source* self = ctx;
    char path[2048];
    FILE* file;
    long length;
    uint8_t* bytes;

    if( record )
        snprintf(path, sizeof(path), "%s/%u/%s/%s", self->root, ref->index->id,
                 ref->group->name, record->name);
    else if( ref->group->type || self->is_directory )
        snprintf(path, sizeof(path), "%s/%u/%s/%u", self->root, ref->index->id,
                 ref->group->name, file_id);
    else
        snprintf(path, sizeof(path), "%s/%u/%s", self->root, ref->index->id, ref->group->name);
    file = fopen(path, "rb");
    if( !file )
        return pb_fail(err, path, "cannot read it (%s)", strerror(errno));
    if( fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return pb_fail(err, path, "cannot read it");
    }
    bytes = RSCACHE_MALLOC((size_t)length + 1);
    assert(bytes);
    if( fread(bytes, 1, (size_t)length, file) != (size_t)length )
    {
        fclose(file);
        RSCACHE_FREE(bytes);
        return pb_fail(err, path, "cannot read it");
    }
    fclose(file);
    if( self->buffer_count == self->buffer_capacity )
    {
        self->buffer_capacity = self->buffer_capacity ? self->buffer_capacity * 2 : 16;
        self->buffers =
            RSCACHE_REALLOC(self->buffers, (size_t)self->buffer_capacity * sizeof(*self->buffers));
        assert(self->buffers);
    }
    self->buffers[self->buffer_count++] = bytes;
    *data = bytes;
    *size = (uint32_t)length;
    return 1;
}

static void
pb_file_close_group(
    void* ctx,
    const struct RSCache_PackBuildRef* ref)
{
    struct pb_file_source* self = ctx;

    (void)ref;
    for( int i = 0; i < self->buffer_count; i++ )
        RSCACHE_FREE(self->buffers[i]);
    self->buffer_count = 0;
    self->id_count = 0;
}

struct RSCache_PackSource*
RSCache_PackFileSourceNew(const char* root)
{
    struct pb_file_source* self;

    assert(root);
    self = RSCACHE_CALLOC(1, sizeof(*self));
    assert(self);
    self->root = RSCache_Strdup(root);
    self->source.ctx = self;
    self->source.open_group = pb_file_open_group;
    self->source.file = pb_file_file;
    self->source.close_group = pb_file_close_group;
    return &self->source;
}

void
RSCache_PackFileSourceFree(struct RSCache_PackSource* source)
{
    struct pb_file_source* self;

    if( !source )
        return;
    self = source->ctx;
    assert(&self->source == source);
    pb_file_close_group(self, NULL);
    RSCACHE_FREE(self->buffers);
    RSCACHE_FREE(self->ids);
    RSCACHE_FREE(self->root);
    RSCACHE_FREE(self);
}
