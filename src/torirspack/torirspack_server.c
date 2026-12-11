/*
 * The server output: see torirspack_server.h for the format.
 */
#include "torirspack_server.h"

#include "cachepack.h"
#include "cp_incremental.h"

#include "archive.h"
#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"
#include "rscache_presence.h"

#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- big-endian ------------------------------------------------------------ */

static void
put32(
    uint8_t* out,
    uint32_t v)
{
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

static uint32_t
get32(const uint8_t* in)
{
    return (uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3];
}

/* ---- the server section ---------------------------------------------------- */

uint32_t
TorirsPack_SectionBound(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record)
{
    uint32_t bound = 4;

    assert(reg);
    assert(record);
    for( int i = 0; i < reg->band_count; i++ )
    {
        const struct RSCache_BandList* list = record->lists[i];

        if( !RSCache_PresenceHas(&record->present, i) )
            continue;
        bound += 8;
        if( record->strings[i] )
            bound += (uint32_t)strlen(record->strings[i]) + 1;
        if( list )
        {
            for( int k = 0; k < list->count * list->arity; k++ )
                bound += 4 + (list->items[k].s ? (uint32_t)strlen(list->items[k].s) + 1 : 0);
        }
    }
    return bound;
}

static uint32_t
put_text(
    uint8_t* out,
    const char* s)
{
    size_t n = strlen(s);

    memcpy(out, s, n);
    out[n] = 0;
    return (uint32_t)n + 1;
}

uint32_t
TorirsPack_SectionEncode(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record,
    uint8_t* out,
    uint32_t out_capacity)
{
    uint32_t at = 0;
    int stated = 0;

    assert(reg);
    assert(record);
    assert(out);
    assert(out_capacity >= TorirsPack_SectionBound(reg, record));
    /* `entries[0, band_count)` ascend by opcode, so the section does too. */
    for( int i = 0; i < reg->band_count; i++ )
    {
        const struct RSCache_RegisterField* field = &reg->entries[i];

        if( !RSCache_PresenceHas(&record->present, i) )
            continue;
        stated++;
        put32(out + at, (uint32_t)field->opcode);
        at += 4;
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING )
        {
            assert(record->strings[i]);
            at += put_text(out + at, record->strings[i]);
        }
        else if( field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            const struct RSCache_BandList* list = record->lists[i];

            assert(list);
            assert(list->count == 0 || list->arity == field->type_count);
            put32(out + at, (uint32_t)list->count);
            at += 4;
            for( int t = 0; t < list->count; t++ )
            {
                for( int e = 0; e < field->type_count; e++ )
                {
                    const struct RSCache_BandValue* v = &list->items[t * list->arity + e];

                    if( RSCache_BandElementIsString(reg, i, e) )
                    {
                        assert(v->s);
                        at += put_text(out + at, v->s);
                    }
                    else
                    {
                        put32(out + at, (uint32_t)v->i);
                        at += 4;
                    }
                }
            }
        }
        else
        {
            assert(field->wire == RSCACHE_REGISTER_WIRE_U1 || field->wire == RSCACHE_REGISTER_WIRE_U2 ||
                   field->wire == RSCACHE_REGISTER_WIRE_U4);
            put32(out + at, (uint32_t)record->values[i]);
            at += 4;
        }
    }
    if( stated == 0 )
        return 0;
    put32(out + at, 0);
    at += 4;
    assert(at <= out_capacity);
    return at;
}

/* A NUL-terminated string at `*at`, copied; NULL when the data ends first. */
static char*
get_text(
    const uint8_t* data,
    uint32_t size,
    uint32_t* at)
{
    uint32_t end = *at;
    char* out;

    while( end < size && data[end] != 0 )
        end++;
    if( end >= size )
        return NULL;
    out = malloc((size_t)(end - *at) + 1);
    assert(out);
    memcpy(out, data + *at, (size_t)(end - *at));
    out[end - *at] = '\0';
    *at = end + 1;
    return out;
}

static int
band_index_of(
    const struct RSCache_Register* reg,
    uint32_t opcode)
{
    for( int i = 0; i < reg->band_count; i++ )
    {
        if( (uint32_t)reg->entries[i].opcode == opcode )
            return i;
    }
    return -1;
}

int
TorirsPack_SectionDecode(
    const struct RSCache_Register* reg,
    struct RSCache_BandRecord* record,
    const uint8_t* data,
    uint32_t size)
{
    uint32_t at = 0;
    uint32_t last = 0;

    assert(reg);
    assert(record);
    assert(data || size == 0);
    RSCache_BandRecordReset(record);
    for( ;; )
    {
        uint32_t opcode;
        int index;
        const struct RSCache_RegisterField* field;

        if( size - at < 4 )
            return -1;
        opcode = get32(data + at);
        at += 4;
        if( opcode == 0 )
            return (int)at;
        if( opcode <= last )
            return -1;
        last = opcode;
        index = band_index_of(reg, opcode);
        if( index < 0 )
            return -1;
        field = &reg->entries[index];
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING )
        {
            char* text = get_text(data, size, &at);

            if( !text )
                return -1;
            RSCache_BandRecordSetString(record, index, text);
            free(text);
            continue;
        }
        if( field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            uint32_t count;

            if( size - at < 4 )
                return -1;
            count = get32(data + at);
            at += 4;
            RSCache_BandRecordAppendTuple(record, index, NULL, 0);
            for( uint32_t t = 0; t < count; t++ )
            {
                struct RSCache_BandValue tuple[RSCACHE_REGISTER_TYPES_MAX];
                int ok = 1;

                memset(tuple, 0, sizeof(tuple));
                for( int e = 0; e < field->type_count && ok; e++ )
                {
                    if( RSCache_BandElementIsString(reg, index, e) )
                    {
                        tuple[e].s = get_text(data, size, &at);
                        ok = tuple[e].s != NULL;
                    }
                    else if( size - at < 4 )
                        ok = 0;
                    else
                    {
                        tuple[e].i = (int32_t)get32(data + at);
                        at += 4;
                    }
                }
                if( ok )
                    RSCache_BandRecordAppendTuple(record, index, tuple, field->type_count);
                for( int e = 0; e < field->type_count; e++ )
                    free(tuple[e].s);
                if( !ok )
                    return -1;
            }
            continue;
        }
        if( size - at < 4 )
            return -1;
        RSCache_BandRecordSet(record, index, (int32_t)get32(data + at));
        at += 4;
    }
}

int
TorirsPack_BandRecordDiff(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* a,
    const struct RSCache_BandRecord* b)
{
    assert(reg);
    assert(a);
    assert(b);
    for( int i = 0; i < reg->band_count; i++ )
    {
        int has_a = RSCache_PresenceHas(&a->present, i);
        const struct RSCache_RegisterField* field = &reg->entries[i];

        if( has_a != (int)RSCache_PresenceHas(&b->present, i) )
            return i;
        if( !has_a )
            continue;
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING )
        {
            if( !a->strings[i] || !b->strings[i] || strcmp(a->strings[i], b->strings[i]) != 0 )
                return i;
        }
        else if( field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            const struct RSCache_BandList* x = a->lists[i];
            const struct RSCache_BandList* y = b->lists[i];

            if( !x || !y || x->count != y->count )
                return i;
            for( int t = 0; t < x->count; t++ )
            {
                for( int e = 0; e < field->type_count; e++ )
                {
                    const struct RSCache_BandValue* u = &x->items[t * x->arity + e];
                    const struct RSCache_BandValue* v = &y->items[t * y->arity + e];

                    if( RSCache_BandElementIsString(reg, i, e) )
                    {
                        if( !u->s || !v->s || strcmp(u->s, v->s) != 0 )
                            return i;
                    }
                    else if( u->i != v->i )
                        return i;
                }
            }
        }
        else if( a->values[i] != b->values[i] )
            return i;
    }
    return -1;
}

uint8_t*
TorirsPack_RecordJoin(
    const uint8_t* client,
    uint32_t client_size,
    const uint8_t* section,
    uint32_t section_size,
    uint32_t* out_size)
{
    static const uint8_t empty[1] = { 0 };
    uint8_t* out;
    uint32_t size;

    assert(out_size);
    assert(section || section_size == 0);
    if( client )
    {
        assert(client_size > 0);
        assert(client[client_size - 1] == 0);
    }
    else
    {
        client = empty;
        client_size = 1;
    }
    size = client_size + section_size + TORIRSPACK_RECORD_TRAILER;
    out = malloc(size);
    assert(out);
    memcpy(out, client, client_size);
    if( section_size )
        memcpy(out + client_size, section, section_size);
    put32(out + client_size + section_size, client_size);
    *out_size = size;
    return out;
}

int
TorirsPack_RecordSplit(
    const uint8_t* data,
    uint32_t size,
    uint32_t* out_client_size,
    uint32_t* out_section_size)
{
    uint32_t client;

    assert(data || size == 0);
    assert(out_client_size);
    assert(out_section_size);
    if( size < 1 + TORIRSPACK_RECORD_TRAILER )
        return 0;
    client = get32(data + size - TORIRSPACK_RECORD_TRAILER);
    if( client < 1 || client > size - TORIRSPACK_RECORD_TRAILER || data[client - 1] != 0 )
        return 0;
    *out_client_size = client;
    *out_section_size = size - TORIRSPACK_RECORD_TRAILER - client;
    return 1;
}

/* ---- id lists -------------------------------------------------------------- */

uint32_t
TorirsPack_IdsEncode(
    const uint32_t* ids,
    int count,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(count >= 0);
    assert(ids || count == 0);
    assert(out);
    assert(out_capacity >= 4 + 4 * (uint32_t)count);
    put32(out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        assert(i == 0 || ids[i] > ids[i - 1]);
        put32(out + 4 + 4 * i, ids[i]);
    }
    return 4 + 4 * (uint32_t)count;
}

int
TorirsPack_IdsDecode(
    const uint8_t* data,
    uint32_t size,
    uint32_t* out,
    int max)
{
    uint32_t count;

    assert(data || size == 0);
    if( size < 4 )
        return -1;
    count = get32(data);
    if( count > (size - 4) / 4 || size != 4 + 4 * count )
        return -1;
    for( uint32_t i = 0; i < count; i++ )
    {
        uint32_t id = get32(data + 4 + 4 * i);

        if( i > 0 && id <= get32(data + 4 * i) )
            return -1;
        if( out && (int)i < max )
            out[i] = id;
    }
    return (int)count;
}

/* ---- the stamp ------------------------------------------------------------- */

static int
compare_cstr(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

uint32_t
TorirsPack_StampTag(
    const struct TorirsPack_Wide* wide,
    char* out,
    size_t out_size)
{
    const char* sorted[TORIRSPACK_WIDE_MAX];
    size_t at;

    assert(wide);
    assert(out);
    assert(out_size > 5);
    at = (size_t)snprintf(out, out_size, "wide=");
    if( wide->all )
        at += (size_t)snprintf(out + at, out_size - at, "all");
    else
    {
        for( int i = 0; i < wide->count; i++ )
            sorted[i] = wide->types[i];
        qsort(sorted, (size_t)wide->count, sizeof(sorted[0]), compare_cstr);
        for( int i = 0; i < wide->count; i++ )
        {
            assert(at < out_size);
            at += (size_t)snprintf(out + at, out_size - at, "%s%s", i ? " " : "", sorted[i]);
        }
    }
    assert(at < out_size);
    assert(at <= RSCACHE_PACKSTAMP_TAG_MAX);
    return (uint32_t)at;
}

int
TorirsPack_StampWriteClient(
    const char* client_dir,
    const struct RSCache_PackStamp* stamp)
{
    char path[1200];
    char text[RSCACHE_PACKSTAMP_TAG_MAX * 2 + 256];
    int length;
    FILE* out;
    int ok;

    assert(client_dir);
    assert(stamp);
    length = RSCache_PackStampWrite(stamp, text, sizeof(text));
    assert(length > 0 && (size_t)length < sizeof(text));
    snprintf(path, sizeof(path), "%s/%s", client_dir, TORIRSPACK_STAMP_FILE);
    out = fopen(path, "wb");
    ok = out && fwrite(text, 1, (size_t)length, out) == (size_t)length;
    if( out && fclose(out) != 0 )
        ok = 0;
    if( !ok )
        fprintf(stderr, "torirspack: cannot write %s\n", path);
    return ok;
}

int
TorirsPack_StampReadClient(
    const char* client_dir,
    struct RSCache_PackStamp* stamp,
    uint32_t* actual_crc)
{
    char path[1200];
    char text[RSCACHE_PACKSTAMP_TAG_MAX * 2 + 512];
    size_t length;
    FILE* in;
    struct RSCache_Dat2Disk* disk;
    uint8_t* master;
    size_t master_size = 0;
    char err[512] = "";

    assert(client_dir);
    assert(stamp);
    assert(actual_crc);
    snprintf(path, sizeof(path), "%s/%s", client_dir, TORIRSPACK_STAMP_FILE);
    in = fopen(path, "rb");
    if( !in )
    {
        fprintf(stderr, "torirspack: %s: no stamp (%s)\n", path, strerror(errno));
        return 0;
    }
    length = fread(text, 1, sizeof(text), in);
    fclose(in);
    if( length == sizeof(text) || !RSCache_PackStampParse(text, length, stamp) )
    {
        fprintf(stderr, "torirspack: %s is not a stamp\n", path);
        return 0;
    }
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(client_dir);
    if( !disk )
    {
        fprintf(stderr, "torirspack: %s is not a dat2 cache\n", client_dir);
        return 0;
    }
    master = RSCache_MasterIndexBuild(disk, &master_size, actual_crc, err, sizeof(err));
    RSCache_MasterIndexFree(master);
    RSCache_Dat2DiskFree(disk);
    if( !master )
    {
        fprintf(stderr, "torirspack: %s: no master index: %s\n", client_dir, err);
        return 0;
    }
    return 1;
}

int
TorirsPack_FindNamedGroup(
    struct RSCache_Dat2Disk* disk,
    const char* name,
    int* out_index,
    int* out_group)
{
    int32_t hash;

    assert(disk);
    assert(name);
    assert(out_index);
    assert(out_group);
    hash = (int32_t)RSCache_ArchiveNameHashDat2((char*)(uintptr_t)name);
    for( int t = 0; t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        struct RSCache_ReferenceTable* table = RSCache_Dat2DiskReferenceTable(disk, t);

        if( !table || !(table->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS) )
            continue;
        for( int g = 0; g < table->archive_count; g++ )
        {
            if( RSCache_ReferenceTableHasArchive(table, g) &&
                RSCache_ReferenceTableIdentifier(table, g) == hash )
            {
                *out_index = t;
                *out_group = g;
                return 1;
            }
        }
    }
    return 0;
}

int
TorirsPack_GroupFilesLoad(
    struct RSCache_Dat2Disk* disk,
    int index,
    int group,
    struct TorirsPack_GroupFiles* out)
{
    struct RSCache_ReferenceTable* table;
    struct RSCache_Dat2DiskArchive* archive;
    int count;

    assert(disk);
    assert(out);
    memset(out, 0, sizeof(*out));
    table = RSCache_Dat2DiskReferenceTable(disk, index);
    if( !table || !RSCache_ReferenceTableHasArchive(table, group) )
        return 0;
    archive = RSCache_Dat2DiskArchiveNewLoad(disk, index, group);
    if( !archive )
        return 0;
    count = RSCache_ReferenceTableChildCount(table, group);
    out->count = count;
    out->ids = malloc((size_t)(count + 1) * sizeof(*out->ids));
    out->data = calloc((size_t)count + 1, sizeof(*out->data));
    out->sizes = malloc((size_t)(count + 1) * sizeof(*out->sizes));
    assert(out->ids);
    assert(out->data);
    assert(out->sizes);
    for( int f = 0; f < count; f++ )
        out->ids[f] = (uint32_t)RSCache_ReferenceTableChildId(table, group, f);
    if( count == 1 )
    {
        out->data[0] = malloc((size_t)archive->data_size + 1);
        assert(out->data[0]);
        memcpy(out->data[0], archive->data, (size_t)archive->data_size);
        out->sizes[0] = (uint32_t)archive->data_size;
    }
    else
    {
        struct RSCache_FileList* files =
            RSCache_FileListNewFromDecode(archive->data, archive->data_size, count);

        if( !files )
        {
            RSCache_Dat2DiskArchiveFree(archive);
            TorirsPack_GroupFilesFree(out);
            return 0;
        }
        for( int f = 0; f < count; f++ )
        {
            out->data[f] = malloc((size_t)files->file_sizes[f] + 1);
            assert(out->data[f]);
            memcpy(out->data[f], files->files[f], (size_t)files->file_sizes[f]);
            out->sizes[f] = (uint32_t)files->file_sizes[f];
        }
        RSCache_FileListFree(files);
    }
    RSCache_Dat2DiskArchiveFree(archive);
    return 1;
}

void
TorirsPack_GroupFilesFree(struct TorirsPack_GroupFiles* files)
{
    if( !files )
        return;
    for( int f = 0; f < files->count && files->data; f++ )
        free(files->data[f]);
    free(files->ids);
    free(files->data);
    free(files->sizes);
    memset(files, 0, sizeof(*files));
}

int
TorirsPack_StampReadServer(
    const char* server_dir,
    struct RSCache_PackStamp* stamp)
{
    struct RSCache_Dat2Disk* disk;
    struct TorirsPack_GroupFiles files;
    int index = 0;
    int group = 0;
    int ok = 0;

    assert(server_dir);
    assert(stamp);
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(server_dir);
    if( !disk )
    {
        fprintf(stderr, "torirspack: %s is not a dat2 cache\n", server_dir);
        return 0;
    }
    if( !TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_STAMP, &index, &group) )
        fprintf(stderr, "torirspack: %s has no `%s` group\n", server_dir, TORIRSPACK_GROUP_STAMP);
    else if( !TorirsPack_GroupFilesLoad(disk, index, group, &files) )
        fprintf(stderr, "torirspack: %s: index %d group %d does not load\n", server_dir, index,
                group);
    else
    {
        ok = files.count == 1 && files.ids[0] == 0 &&
             RSCache_PackStampParse((const char*)files.data[0], files.sizes[0], stamp);
        if( !ok )
            fprintf(stderr, "torirspack: %s: index %d group %d is not a stamp\n", server_dir,
                    index, group);
        TorirsPack_GroupFilesFree(&files);
    }
    RSCache_Dat2DiskFree(disk);
    return ok;
}

/* ---- the server output ----------------------------------------------------- */

struct ts_entry
{
    uint32_t id;
    char* name;
    uint8_t* data;
    uint32_t size;
};

struct ts_list
{
    int count;
    int capacity;
    struct ts_entry* items;
};

struct ts_type
{
    const struct RSCache_PackRevIndex* index;
    const struct RSCache_PackRevGroup* group;
    const struct RSCache_PackRevType* layout;
    /** Two-section records (TorirsPack_ServerDeclare); else a name table. */
    int records;
    struct ts_list bodies;
    struct ts_list bands;
    int has_default;
    uint8_t* default_section;
    uint32_t default_size;
    /* The register as the build used it: `fields/<type>.ini`'s bytes, and
     * what they parse to (NULL: the type has none). */
    char* register_text;
    uint32_t register_size;
    struct RSCache_Register* reg;
    /* Built by ServerBuild: the group's files, ascending. */
    int file_count;
    uint32_t* file_ids;
    uint8_t** files;
    uint32_t* file_sizes;
    /* client_ids' file for this type. */
    uint8_t* client_ids;
    uint32_t client_ids_size;
};

struct TorirsPack_Server
{
    const struct RSCache_PackRevConfig* config;
    int output;
    uint32_t bit;
    uint32_t client_bits;
    int type_count;
    struct ts_type* types;
    /* The build. */
    char stamp_text[RSCACHE_PACKSTAMP_TAG_MAX * 2 + 256];
    uint32_t stamp_size;
    int client_id_group_count;
    uint32_t* client_id_groups;
    /* the `fields` group: the group ids of the types with a register */
    int register_group_count;
    uint32_t* register_groups;
    /* The scripts (TorirsPack_ServerScripts): sscompile's output directory,
     * the index whose pack file is its scripts.pack, scripts.info's bytes and
     * script.dbg's (NULL when it has none); the blob the build is writing. */
    char* scripts_dir;
    const struct RSCache_PackRevIndex* scripts_index;
    uint8_t scripts_info[TORIRSPACK_SCRIPTS_INFO_SIZE];
    int32_t scripts_entry_count;
    int32_t scripts_version;
    uint8_t* scripts_dbg;
    uint32_t scripts_dbg_size;
    uint32_t scripts_files[3];
    uint8_t scripts_index_id[4];
    int scripts_file_count;
    uint8_t* blob;
    int scripts_written;
};

struct TorirsPack_Server*
TorirsPack_ServerNew(
    const struct RSCache_PackRevConfig* config,
    int output)
{
    struct TorirsPack_Server* server = calloc(1, sizeof(*server));
    int capacity = 0;

    assert(server);
    assert(config);
    assert(output >= 0);
    assert(output < config->output_count);
    server->config = config;
    server->output = output;
    server->bit = 1u << output;
    server->client_bits = TorirsPack_ClientOutputs(config);
    for( int i = 0; i < config->index_count; i++ )
        capacity += config->indexes[i].group_count;
    server->types = calloc((size_t)capacity + 1, sizeof(*server->types));
    assert(server->types);
    for( int i = 0; i < config->index_count; i++ )
    {
        const struct RSCache_PackRevIndex* index = &config->indexes[i];

        if( !(index->outputs & server->bit) )
            continue;
        for( int g = 0; g < index->group_count; g++ )
        {
            const struct RSCache_PackRevGroup* group = &index->groups[g];

            if( !group->type || !(group->outputs & server->bit) )
                continue;
            server->types[server->type_count].index = index;
            server->types[server->type_count].group = group;
            server->types[server->type_count].layout = group->type;
            server->type_count++;
        }
    }
    return server;
}

static void
ts_list_free(struct ts_list* list)
{
    for( int i = 0; i < list->count; i++ )
    {
        free(list->items[i].name);
        free(list->items[i].data);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static void
ts_type_files_free(struct ts_type* t)
{
    for( int f = 0; f < t->file_count; f++ )
        free(t->files[f]);
    free(t->files);
    free(t->file_ids);
    free(t->file_sizes);
    free(t->client_ids);
    t->files = NULL;
    t->file_ids = NULL;
    t->file_sizes = NULL;
    t->client_ids = NULL;
    t->file_count = 0;
    t->client_ids_size = 0;
}

void
TorirsPack_ServerFree(struct TorirsPack_Server* server)
{
    if( !server )
        return;
    for( int t = 0; t < server->type_count; t++ )
    {
        ts_list_free(&server->types[t].bodies);
        ts_list_free(&server->types[t].bands);
        free(server->types[t].default_section);
        free(server->types[t].register_text);
        free(server->types[t].reg);
        ts_type_files_free(&server->types[t]);
    }
    free(server->types);
    free(server->client_id_groups);
    free(server->register_groups);
    free(server->scripts_dir);
    free(server->scripts_dbg);
    free(server->blob);
    free(server);
}

static struct ts_type*
ts_type_named(
    struct TorirsPack_Server* server,
    const char* name)
{
    for( int t = 0; t < server->type_count; t++ )
    {
        if( strcmp(server->types[t].layout->name, name) == 0 )
            return &server->types[t];
    }
    return NULL;
}

int
TorirsPack_ServerDeclare(
    struct TorirsPack_Server* server,
    const char* type)
{
    struct ts_type* t;

    assert(server);
    assert(type);
    t = ts_type_named(server, type);
    if( !t )
        return 0;
    t->records = 1;
    return 1;
}

static void
ts_list_add(
    struct ts_list* list,
    uint32_t id,
    const char* name,
    uint8_t* data,
    uint32_t size)
{
    if( list->count == list->capacity )
    {
        list->capacity = list->capacity ? list->capacity * 2 : 256;
        list->items = realloc(list->items, (size_t)list->capacity * sizeof(*list->items));
        assert(list->items);
    }
    list->items[list->count].id = id;
    list->items[list->count].name = strdup(name);
    assert(list->items[list->count].name);
    list->items[list->count].data = data;
    list->items[list->count].size = size;
    list->count++;
}

int
TorirsPack_ServerAddBody(
    struct TorirsPack_Server* server,
    const char* type,
    uint32_t id,
    const char* name,
    const uint8_t* data,
    uint32_t size)
{
    struct ts_type* t;
    uint8_t* copy;

    assert(server);
    assert(type);
    assert(name);
    assert(data);
    t = ts_type_named(server, type);
    assert(t);
    assert(t->records);
    if( size == 0 || data[size - 1] != 0 )
    {
        fprintf(stderr, "torirspack: %s [%s]: its client body does not end with opcode 0\n",
                type, name);
        return 0;
    }
    copy = malloc(size);
    assert(copy);
    memcpy(copy, data, size);
    ts_list_add(&t->bodies, id, name, copy, size);
    return 1;
}

int
TorirsPack_ServerAddBand(
    struct TorirsPack_Server* server,
    const char* type,
    int64_t id,
    const char* name,
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record)
{
    struct ts_type* t;
    uint32_t bound;
    uint8_t* section;
    uint32_t size;

    assert(server);
    assert(type);
    assert(name);
    assert(reg);
    assert(record);
    assert(id >= -1);
    t = ts_type_named(server, type);
    assert(t);
    assert(t->records);
    if( !t->reg || (reg != t->reg && !TorirsPack_RegisterSame(reg, t->reg)) )
    {
        fprintf(stderr,
                "torirspack: %s [%s]: its band was made with a register that is not the one "
                "the cache stores (%s)\n",
                type, name, t->reg ? "they differ" : "the type has none");
        return 0;
    }
    bound = TorirsPack_SectionBound(reg, record);
    section = malloc(bound);
    assert(section);
    size = TorirsPack_SectionEncode(reg, record, section, bound);
    if( id < 0 )
    {
        assert(!t->has_default);
        t->has_default = 1;
        t->default_section = size ? section : NULL;
        t->default_size = size;
        if( !size )
            free(section);
        return 1;
    }
    if( size == 0 )
    {
        /* A band with no stated field is no section: the record is its client
         * body alone, as a record the band never named. */
        free(section);
        return 1;
    }
    ts_list_add(&t->bands, (uint32_t)id, name, section, size);
    return 1;
}

int
TorirsPack_RegisterSame(
    const struct RSCache_Register* a,
    const struct RSCache_Register* b)
{
    struct RSCache_Register* x;
    struct RSCache_Register* y;
    int same;

    assert(a);
    assert(b);
    x = malloc(sizeof(*x));
    y = malloc(sizeof(*y));
    assert(x);
    assert(y);
    memcpy(x, a, sizeof(*x));
    memcpy(y, b, sizeof(*y));
    /* Where the text came from is not part of what it says. */
    x->from_file = 0;
    y->from_file = 0;
    same = memcmp(x, y, sizeof(*x)) == 0;
    free(x);
    free(y);
    return same;
}

int
TorirsPack_ServerAddRegister(
    struct TorirsPack_Server* server,
    const char* type,
    const char* text,
    uint32_t size)
{
    struct ts_type* t;

    assert(server);
    assert(type);
    assert(text || size == 0);
    t = ts_type_named(server, type);
    assert(t);
    assert(t->records);
    assert(!t->register_text);
    t->reg = malloc(sizeof(*t->reg));
    assert(t->reg);
    RSCache_RegisterParse(t->reg, type, text ? text : "", size);
    if( t->reg->rejected || (t->reg->band_count > 0 && RSCache_RegisterCheck(t->reg) != 0) )
    {
        fprintf(stderr, "torirspack: fields/%s.ini is not a register a reader can use\n", type);
        free(t->reg);
        t->reg = NULL;
        return 0;
    }
    t->register_text = malloc((size_t)size + 1);
    assert(t->register_text);
    if( size )
        memcpy(t->register_text, text, size);
    t->register_text[size] = '\0';
    t->register_size = size;
    return 1;
}

/* `<dir>/fields/<type>.ini`, whole: 1 with an allocation, 0 when there is no
 * such file, -1 when it does not read. */
static int
read_register_file(
    const char* dir,
    const char* type,
    char** out,
    uint32_t* out_size)
{
    char path[1200];
    FILE* file;
    long size;

    snprintf(path, sizeof(path), "%s/fields/%s.ini", dir, type);
    file = fopen(path, "rb");
    if( !file )
        return 0;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(file);
        return -1;
    }
    *out = malloc((size_t)size + 1);
    assert(*out);
    if( fread(*out, 1, (size_t)size, file) != (size_t)size )
    {
        fprintf(stderr, "torirspack: %s: short read\n", path);
        fclose(file);
        free(*out);
        *out = NULL;
        return -1;
    }
    fclose(file);
    *out_size = (uint32_t)size;
    return 1;
}

/* `path` whole: 1 with an allocation (`*out` NUL-terminated past `*out_size`),
 * 0 when there is no such file, -1 when it does not read. */
static int
read_whole_file(
    const char* path,
    uint8_t** out,
    uint32_t* out_size)
{
    FILE* file = fopen(path, "rb");
    long size;

    *out = NULL;
    *out_size = 0;
    if( !file )
        return 0;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return -1;
    }
    *out = malloc((size_t)size + 1);
    assert(*out);
    if( size > 0 && fread(*out, 1, (size_t)size, file) != (size_t)size )
    {
        fclose(file);
        free(*out);
        *out = NULL;
        return -1;
    }
    fclose(file);
    (*out)[size] = 0;
    *out_size = (uint32_t)size;
    return 1;
}

int
TorirsPack_ServerScripts(
    struct TorirsPack_Server* server,
    const char* dir)
{
    char path[1200];
    uint8_t* info = NULL;
    uint32_t info_size = 0;
    int r;

    assert(server);
    assert(dir);
    assert(!server->scripts_dir);
    snprintf(path, sizeof(path), "%s/%s", dir, TORIRSPACK_SCRIPTS_INFO);
    r = read_whole_file(path, &info, &info_size);
    if( r <= 0 || info_size != TORIRSPACK_SCRIPTS_INFO_SIZE )
    {
        fprintf(stderr, "torirspack: %s: %s (sscompile writes it beside script.dat)\n", path,
                r == 0 ? "missing" : (r < 0 ? "does not read" : "is not 8 bytes"));
        free(info);
        return 0;
    }
    memcpy(server->scripts_info, info, TORIRSPACK_SCRIPTS_INFO_SIZE);
    free(info);
    server->scripts_entry_count = (int32_t)get32(server->scripts_info);
    server->scripts_version = (int32_t)get32(server->scripts_info + 4);
    if( server->scripts_entry_count < 0 )
    {
        fprintf(stderr, "torirspack: %s: a negative script count\n", path);
        return 0;
    }
    snprintf(path, sizeof(path), "%s/script.dbg", dir);
    r = read_whole_file(path, &server->scripts_dbg, &server->scripts_dbg_size);
    if( r < 0 )
    {
        fprintf(stderr, "torirspack: %s does not read\n", path);
        return 0;
    }
    server->scripts_file_count = 0;
    server->scripts_files[server->scripts_file_count++] = TORIRSPACK_SCRIPTS_FILE_INFO;
    if( server->scripts_dbg )
        server->scripts_files[server->scripts_file_count++] = TORIRSPACK_SCRIPTS_FILE_DBG;
    server->scripts_files[server->scripts_file_count++] = TORIRSPACK_SCRIPTS_FILE_INDEX;
    server->scripts_dir = strdup(dir);
    assert(server->scripts_dir);
    return 1;
}

/* ---- gathering through cachepack ------------------------------------------- */

static int
sink_body(
    void* user,
    enum CP_TypeId type,
    int id,
    const char* name,
    const uint8_t* data,
    uint32_t size)
{
    assert(id >= 0);
    return TorirsPack_ServerAddBody(user, cp_type(type)->name, (uint32_t)id, name, data, size);
}

static int
sink_band(
    void* user,
    enum CP_TypeId type,
    int id,
    const char* name,
    const struct RSCache_Register* fields,
    const struct RSCache_BandRecord* record)
{
    return TorirsPack_ServerAddBand(user, cp_type(type)->name, id, name, fields, record);
}

int
TorirsPack_ServerCollect(
    struct TorirsPack_Server* server,
    struct CP_Ctx* ctx)
{
    struct CP_ServerSink sink;
    int unresolved_before;
    int membership_errors = 0;
    int records = 0;
    int ok = 1;

    assert(server);
    assert(ctx);
    for( int t = 0; t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];
        int cp = cp_type_by_name(type->layout->name);

        if( cp < 0 )
            continue; /* a name table */
        if( cp_type((enum CP_TypeId)cp)->config_kind != (int)type->group->id )
        {
            fprintf(stderr,
                    "%s:%d: %s is config group %d in this cachepack, not %u\n",
                    type->group->pack, type->group->line, type->layout->name,
                    cp_type((enum CP_TypeId)cp)->config_kind, type->group->id);
            ok = 0;
            continue;
        }
        type->records = 1;
    }
    if( !ok )
        return 0;
    /* The register each type's bands are made with, stored as its text: the
     * band sink checks every band against it. */
    for( int t = 0; t < server->type_count && ok; t++ )
    {
        struct ts_type* type = &server->types[t];
        char* text = NULL;
        uint32_t size = 0;
        int r;

        if( !type->records )
            continue;
        r = read_register_file(ctx->srcdir, type->layout->name, &text, &size);
        if( r < 0 )
            ok = 0;
        else if( r > 0 )
        {
            if( !TorirsPack_ServerAddRegister(server, type->layout->name, text, size) )
                ok = 0;
            free(text);
        }
    }
    if( !ok )
        return 0;

    memset(&sink, 0, sizeof(sink));
    sink.user = server;
    sink.body = sink_body;
    sink.band = sink_band;
    unresolved_before = ctx->warn_unresolved_name;
    cp_server_sink_set(&sink);
    printf("Gathering the server records from %s\n", ctx->srcdir);
    for( int t = 0; t < server->type_count && ok; t++ )
    {
        struct ts_type* type = &server->types[t];
        int total = 0;

        if( !type->records )
            continue;
        if( cp_server_pack_type(ctx, (enum CP_TypeId)cp_type_by_name(type->layout->name), "",
                                &total, &membership_errors) < 0 )
        {
            fprintf(stderr, "torirspack: %s: the server half did not pack (see above)\n",
                    type->layout->name);
            ok = 0;
        }
        records += type->bodies.count;
    }
    cp_server_sink_set(NULL);
    if( !ok )
        return 0;
    printf("Gathered %d client body(ies); %d unresolved name(s), %d membership error(s)\n",
           records, ctx->warn_unresolved_name - unresolved_before, membership_errors);
    /* today's `pack --server-only` verdicts, in its order */
    if( membership_errors )
        printf("Membership: %d record(s) state a server field pack/<ns>.server does not "
               "claim\n",
               membership_errors);
    if( !cp_defaults_verdict(ctx) )
        return 0;
    return ctx->warn_unresolved_name == unresolved_before && membership_errors == 0;
}

/* ---- building ------------------------------------------------------------- */

static int
entry_order(
    const void* a,
    const void* b)
{
    const struct ts_entry* x = a;
    const struct ts_entry* y = b;

    return x->id < y->id ? -1 : (x->id > y->id ? 1 : 0);
}

static int
id_order(
    const void* a,
    const void* b)
{
    uint32_t x = *(const uint32_t*)a;
    uint32_t y = *(const uint32_t*)b;

    return x < y ? -1 : (x > y ? 1 : 0);
}

static int
build_error(
    int* errors,
    const char* fmt,
    ...)
{
    va_list args;

    if( (*errors)++ < 20 )
    {
        va_start(args, fmt);
        fprintf(stderr, "torirspack: ");
        vfprintf(stderr, fmt, args);
        fprintf(stderr, "\n");
        va_end(args);
    }
    return 0;
}

/* One records type: merge bodies and bands by id, check them against the
 * layout, and lay out its files and its client-id list. */
static int
ts_type_build(
    struct TorirsPack_Server* server,
    struct ts_type* t,
    int* errors)
{
    const struct RSCache_PackRevType* layout = t->layout;
    int capacity = t->bodies.count + t->bands.count + 1;
    uint32_t* client = malloc((size_t)capacity * sizeof(*client));
    int client_count = 0;
    int b = 0;
    int s = 0;
    int listed = 0;
    int no_body = 0;
    int errors_before = *errors;

    assert(client);
    if( t->bodies.count > 1 )
        qsort(t->bodies.items, (size_t)t->bodies.count, sizeof(struct ts_entry), entry_order);
    if( t->bands.count > 1 )
        qsort(t->bands.items, (size_t)t->bands.count, sizeof(struct ts_entry), entry_order);
    t->file_ids = malloc((size_t)capacity * sizeof(*t->file_ids));
    t->files = calloc((size_t)capacity, sizeof(*t->files));
    t->file_sizes = malloc((size_t)capacity * sizeof(*t->file_sizes));
    assert(t->file_ids);
    assert(t->files);
    assert(t->file_sizes);
    while( b < t->bodies.count || s < t->bands.count )
    {
        const struct ts_entry* body = b < t->bodies.count ? &t->bodies.items[b] : NULL;
        const struct ts_entry* band = s < t->bands.count ? &t->bands.items[s] : NULL;
        const struct RSCache_PackRevRecord* record;
        uint32_t id;
        const char* name;

        if( body && band && body->id != band->id )
        {
            if( body->id < band->id )
                band = NULL;
            else
                body = NULL;
        }
        id = body ? body->id : band->id;
        name = body ? body->name : band->name;
        if( body )
            b++;
        if( band )
            s++;
        if( (body && b < t->bodies.count && t->bodies.items[b].id == id) ||
            (band && s < t->bands.count && t->bands.items[s].id == id) )
            build_error(errors, "%s: two records share id %u ([%s])", layout->name, id, name);
        if( body && band && strcmp(body->name, band->name) != 0 )
            build_error(errors, "%s %u: the body is [%s] and the band [%s]", layout->name, id,
                        body->name, band->name);
        record = RSCache_PackRevRecordNamed(layout, name);
        if( !record )
            build_error(errors, "%s [%s] (id %u) is not in any of the type's tables",
                        layout->name, name, id);
        else if( record->id != id )
            build_error(errors, "%s [%s] is %u in the tree's names and %u in the layout",
                        layout->name, name, id, record->id);
        else if( !(record->outputs & server->bit) )
            build_error(errors, "%s [%s]: no table the %s output lists names it", layout->name,
                        name, server->config->outputs[server->output].name);
        if( id == TORIRSPACK_DEFAULT_RECORD || id > TORIRSPACK_ID_MAX )
            build_error(errors, "%s [%s]: id %u is reserved", layout->name, name, id);
        if( !body )
            no_body++;
        t->file_ids[t->file_count] = id;
        t->files[t->file_count] =
            TorirsPack_RecordJoin(body ? body->data : NULL, body ? body->size : 0,
                                  band ? band->data : NULL, band ? band->size : 0,
                                  &t->file_sizes[t->file_count]);
        t->file_count++;
        if( record && (record->outputs & server->client_bits) )
            client[client_count++] = id;
    }
    if( t->has_default )
    {
        /* In id order: below the server range, above every client id. */
        int at = t->file_count;

        while( at > 0 && t->file_ids[at - 1] > TORIRSPACK_DEFAULT_RECORD )
        {
            t->file_ids[at] = t->file_ids[at - 1];
            t->files[at] = t->files[at - 1];
            t->file_sizes[at] = t->file_sizes[at - 1];
            at--;
        }
        t->file_ids[at] = TORIRSPACK_DEFAULT_RECORD;
        t->files[at] = TorirsPack_RecordJoin(NULL, 0, t->default_section, t->default_size,
                                             &t->file_sizes[at]);
        t->file_count++;
    }
    /* A name a table lists with no block in the tree is left out, as today's
     * pack leaves it out (docs/PACK_REVCONFIG.md, "Name tables"): counted. */
    for( int i = 0; i < layout->record_count; i++ )
    {
        const struct RSCache_PackRevRecord* record = &layout->records[i];

        if( (record->outputs & server->bit) &&
            !bsearch(&record->id, t->file_ids, (size_t)t->file_count, sizeof(uint32_t),
                     id_order) )
            listed++;
    }
    if( listed )
        printf("  %-11s %d name(s) the output lists have no record in the tree: left out\n",
               layout->name, listed);
    t->client_ids_size = 4 + 4 * (uint32_t)client_count;
    t->client_ids = malloc(t->client_ids_size);
    assert(t->client_ids);
    TorirsPack_IdsEncode(client, client_count, t->client_ids, t->client_ids_size);
    free(client);
    printf("  %-11s %6d record(s) (%d with a server section, %d without a client body)%s, "
           "%d client-visible\n",
           layout->name, t->file_count - t->has_default, t->bands.count, no_body,
           t->has_default ? " + [default]" : "", client_count);
    return *errors == errors_before;
}

/* ---- the source PackBuild reads ------------------------------------------- */

/* The index of the server output whose pack file is `<scripts>/scripts.pack`:
 * one group per script, group id = script id, its blob the group's one file. */
static void
ts_find_scripts_index(
    struct TorirsPack_Server* server,
    int* errors)
{
    char want[1200];
    char* want_real;

    snprintf(want, sizeof(want), "%s/%s", server->scripts_dir, TORIRSPACK_SCRIPTS_PACK);
    want_real = realpath(want, NULL);
    if( !want_real )
    {
        build_error(errors, "%s: missing (sscompile writes it with the blobs)", want);
        return;
    }
    for( int i = 0; i < server->config->index_count && !server->scripts_index; i++ )
    {
        const struct RSCache_PackRevIndex* index = &server->config->indexes[i];

        for( int p = 0; p < index->pack_count; p++ )
        {
            char* real;

            if( index->packs[p].output != server->output )
                continue;
            real = realpath(index->packs[p].path, NULL);
            if( real && strcmp(real, want_real) == 0 )
                server->scripts_index = index;
            free(real);
        }
    }
    if( !server->scripts_index )
        build_error(errors, "[sources] scripts is %s, and no index of the %s output names %s "
                            "as its pack file",
                    server->scripts_dir, server->config->outputs[server->output].name, want);
    else
    {
        const struct RSCache_PackRevIndex* index = server->scripts_index;

        for( int g = 0; g < index->group_count; g++ )
        {
            if( index->groups[g].type )
                build_error(errors, "the scripts index %u holds a type (%s)", index->id,
                            index->groups[g].name);
            else if( (int64_t)index->groups[g].id >= server->scripts_entry_count )
                build_error(errors, "script %u %s is past the %d ids scripts.info states",
                            index->groups[g].id, index->groups[g].name,
                            server->scripts_entry_count);
        }
        printf("  scripts    index %u: %d script(s) of %d id(s), compiler version %d, %s\n",
               index->id, index->group_count, server->scripts_entry_count,
               server->scripts_version, server->scripts_dbg ? "script.dbg" : "no script.dbg");
    }
    free(want_real);
}

/* Does the output list a group of this name (in any index)? */
static int
ts_output_has_group(
    const struct TorirsPack_Server* server,
    const char* name)
{
    for( int i = 0; i < server->config->index_count; i++ )
    {
        const struct RSCache_PackRevIndex* index = &server->config->indexes[i];

        if( !(index->outputs & server->bit) )
            continue;
        for( int g = 0; g < index->group_count; g++ )
        {
            if( (index->groups[g].outputs & server->bit) && index->groups[g].name &&
                strcmp(index->groups[g].name, name) == 0 )
                return 1;
        }
    }
    return 0;
}

struct ts_source
{
    struct TorirsPack_Server* server;
};

static struct ts_type*
ts_type_of_group(
    struct TorirsPack_Server* server,
    const struct RSCache_PackRevGroup* group)
{
    for( int t = 0; t < server->type_count; t++ )
    {
        if( server->types[t].group == group )
            return &server->types[t];
    }
    return NULL;
}

/* Does `index` hold a two-section records type? Its other types are then an
 * error, not name tables, and it stores no name hashes. */
static int
index_has_records(
    const struct TorirsPack_Server* server,
    const struct RSCache_PackRevIndex* index)
{
    for( int t = 0; t < server->type_count; t++ )
    {
        if( server->types[t].index == index && server->types[t].records )
            return 1;
    }
    return 0;
}

static int
src_fail(
    struct RSCache_PackRevError* err,
    const struct RSCache_PackRevGroup* group,
    const char* fmt,
    ...)
{
    va_list args;

    snprintf(err->file, sizeof(err->file), "%s", group->pack ? group->pack : "");
    err->line = group->line;
    va_start(args, fmt);
    vsnprintf(err->message, sizeof(err->message), fmt, args);
    va_end(args);
    return 0;
}

static int
src_open_group(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    struct RSCache_PackGroupFormat* format,
    struct RSCache_PackRevError* err)
{
    struct TorirsPack_Server* server = ((struct ts_source*)ctx)->server;
    const struct RSCache_PackRevGroup* group = ref->group;
    struct ts_type* t = ts_type_of_group(server, group);

    if( server->scripts_index && ref->index == server->scripts_index )
        return 1; /* one file, id 0: the blob */
    if( t && t->records )
    {
        format->file_count = t->file_count;
        format->file_ids = t->file_ids;
        if( t->file_count == 0 )
            return src_fail(err, group, "%s: the tree has no record of this type",
                            group->name);
        return 1;
    }
    if( t )
    {
        if( index_has_records(server, ref->index) )
            return src_fail(err, group, "%s is a type the server's packer cannot encode "
                                        "(not one of cachepack's config types)",
                            group->name);
        return 1; /* a name table: the layout's records, by id (the default) */
    }
    if( strcmp(group->name, TORIRSPACK_GROUP_STAMP) == 0 )
        return 1;
    if( strcmp(group->name, TORIRSPACK_GROUP_CLIENT_IDS) == 0 )
    {
        format->file_count = server->client_id_group_count;
        format->file_ids = server->client_id_groups;
        return 1;
    }
    if( strcmp(group->name, TORIRSPACK_GROUP_SCRIPTS) == 0 && server->scripts_dir )
    {
        format->file_count = server->scripts_file_count;
        format->file_ids = server->scripts_files;
        return 1;
    }
    if( strcmp(group->name, TORIRSPACK_GROUP_FIELDS) == 0 )
    {
        format->file_count = server->register_group_count;
        format->file_ids = server->register_groups;
        if( server->register_group_count == 0 )
            return src_fail(err, group, "%s: no type of this output has a register",
                            group->name);
        return 1;
    }
    return src_fail(err, group, "the server output has no source for group %s", group->name);
}

static int
src_file(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    uint32_t file_id,
    const struct RSCache_PackRevRecord* record,
    const uint8_t** data,
    uint32_t* size,
    struct RSCache_PackRevError* err)
{
    struct TorirsPack_Server* server = ((struct ts_source*)ctx)->server;
    const struct RSCache_PackRevGroup* group = ref->group;
    struct ts_type* t = ts_type_of_group(server, group);

    if( server->scripts_index && ref->index == server->scripts_index )
    {
        char path[1300];
        size_t name_length = strlen(group->name);
        int r;

        free(server->blob);
        server->blob = NULL;
        snprintf(path, sizeof(path), "%s/%s/%u", server->scripts_dir, TORIRSPACK_SCRIPTS_BLOBS,
                 group->id);
        r = read_whole_file(path, &server->blob, size);
        if( r <= 0 || *size == 0 )
            return src_fail(err, group, "%s: %s", path,
                            r == 0 ? "missing" : (r < 0 ? "does not read" : "empty"));
        /* A script's body starts with its own name: the pack line and the
         * blob must be one script. */
        if( *size <= name_length || memcmp(server->blob, group->name, name_length) != 0 ||
            server->blob[name_length] != 0 )
            return src_fail(err, group, "%s is not script %s's body (it names another)", path,
                            group->name);
        server->scripts_written++;
        *data = server->blob;
        return 1;
    }
    if( t && t->records )
    {
        const uint32_t* at = bsearch(&file_id, t->file_ids, (size_t)t->file_count,
                                     sizeof(uint32_t), id_order);

        if( !at )
            return src_fail(err, group, "%s: no file %u", group->name, file_id);
        *data = t->files[at - t->file_ids];
        *size = t->file_sizes[at - t->file_ids];
        return 1;
    }
    if( t )
    {
        if( !record )
            return src_fail(err, group, "%s: no name %u", group->name, file_id);
        *data = (const uint8_t*)record->name;
        *size = (uint32_t)strlen(record->name);
        return 1;
    }
    if( strcmp(group->name, TORIRSPACK_GROUP_STAMP) == 0 )
    {
        *data = (const uint8_t*)server->stamp_text;
        *size = server->stamp_size;
        return 1;
    }
    if( strcmp(group->name, TORIRSPACK_GROUP_SCRIPTS) == 0 )
    {
        if( file_id == TORIRSPACK_SCRIPTS_FILE_INFO )
        {
            *data = server->scripts_info;
            *size = TORIRSPACK_SCRIPTS_INFO_SIZE;
            return 1;
        }
        if( file_id == TORIRSPACK_SCRIPTS_FILE_INDEX )
        {
            put32(server->scripts_index_id, server->scripts_index->id);
            *data = server->scripts_index_id;
            *size = 4;
            return 1;
        }
        *data = server->scripts_dbg;
        *size = server->scripts_dbg_size;
        return 1;
    }
    /* client_ids and fields: file id = a records type's group id */
    for( int k = 0; k < server->type_count; k++ )
    {
        struct ts_type* type = &server->types[k];

        if( !type->records || type->group->id != file_id )
            continue;
        if( strcmp(group->name, TORIRSPACK_GROUP_FIELDS) == 0 )
        {
            if( !type->reg )
                break;
            *data = (const uint8_t*)type->register_text;
            *size = type->register_size;
            return 1;
        }
        *data = type->client_ids;
        *size = type->client_ids_size;
        return 1;
    }
    return src_fail(err, group, "%s: no file %u", group->name, file_id);
}

static void
src_index_format(
    void* ctx,
    const struct RSCache_PackRevConfig* config,
    int output,
    const struct RSCache_PackRevIndex* index,
    struct RSCache_PackIndexFormat* format)
{
    struct TorirsPack_Server* server = ctx;

    format->protocol = 7;
    format->named = !index_has_records(server, index);
}

int
TorirsPack_ServerBuild(
    struct TorirsPack_Server* server,
    const struct RSCache_PackStamp* stamp,
    const char* out_dir,
    uint32_t* out_master_crc,
    struct RSCache_PackRevError* err)
{
    struct RSCache_PackSource source;
    struct RSCache_PackBuildOptions options;
    struct ts_source state;
    int errors = 0;
    int length;
    int ok;

    assert(server);
    assert(stamp);
    assert(out_dir);
    assert(out_master_crc);
    assert(err);
    memset(err, 0, sizeof(*err));

    printf("Laying out the %s output\n", server->config->outputs[server->output].name);
    free(server->client_id_groups);
    server->client_id_groups = malloc(((size_t)server->type_count + 1) * sizeof(uint32_t));
    assert(server->client_id_groups);
    server->client_id_group_count = 0;
    for( int t = 0; t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];

        if( !type->records )
            continue;
        ts_type_files_free(type);
        ts_type_build(server, type, &errors);
        server->client_id_groups[server->client_id_group_count++] = type->group->id;
    }
    qsort(server->client_id_groups, (size_t)server->client_id_group_count, sizeof(uint32_t),
          id_order);
    free(server->register_groups);
    server->register_groups = malloc(((size_t)server->type_count + 1) * sizeof(uint32_t));
    assert(server->register_groups);
    server->register_group_count = 0;
    for( int t = 0; t < server->type_count; t++ )
    {
        if( server->types[t].records && server->types[t].reg )
            server->register_groups[server->register_group_count++] = server->types[t].group->id;
    }
    if( server->register_group_count > 1 )
        qsort(server->register_groups, (size_t)server->register_group_count, sizeof(uint32_t),
              id_order);
    server->scripts_index = NULL;
    server->scripts_written = 0;
    if( server->scripts_dir )
    {
        ts_find_scripts_index(server, &errors);
        if( !ts_output_has_group(server, TORIRSPACK_GROUP_SCRIPTS) )
            build_error(&errors, "the layout packs scripts, and the %s output lists no `%s` "
                                 "group for their count and compiler version",
                        server->config->outputs[server->output].name, TORIRSPACK_GROUP_SCRIPTS);
    }
    else if( ts_output_has_group(server, TORIRSPACK_GROUP_SCRIPTS) )
        build_error(&errors, "the %s output lists a `%s` group, and the layout names no "
                             "[sources] scripts directory to fill it from",
                    server->config->outputs[server->output].name, TORIRSPACK_GROUP_SCRIPTS);
    if( server->register_group_count > 0 && !ts_output_has_group(server, TORIRSPACK_GROUP_FIELDS) )
        build_error(&errors,
                    "%d type(s) have a register, and the %s output lists no `%s` group to hold "
                    "it (the server-only index's pack file, docs/PACK_REVCONFIG.md)",
                    server->register_group_count, server->config->outputs[server->output].name,
                    TORIRSPACK_GROUP_FIELDS);
    for( int i = 1; i < server->client_id_group_count; i++ )
    {
        if( server->client_id_groups[i] == server->client_id_groups[i - 1] )
            build_error(&errors, "two config types share group %u", server->client_id_groups[i]);
    }
    if( errors )
    {
        snprintf(err->message, sizeof(err->message),
                 "%d record(s) do not agree with the layout (the first are above)", errors);
        return 0;
    }

    length = RSCache_PackStampWrite(stamp, server->stamp_text, sizeof(server->stamp_text));
    assert(length > 0 && (size_t)length < sizeof(server->stamp_text));
    server->stamp_size = (uint32_t)length;

    memset(&state, 0, sizeof(state));
    state.server = server;
    memset(&source, 0, sizeof(source));
    source.ctx = &state;
    source.open_group = src_open_group;
    source.file = src_file;
    memset(&options, 0, sizeof(options));
    options.ctx = server;
    options.index_format = src_index_format;
    ok = RSCache_PackBuild(server->config, server->config->outputs[server->output].name, &source,
                           out_dir, &options, out_master_crc, err);
    return ok;
}
