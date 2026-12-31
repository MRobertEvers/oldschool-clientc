/*
 * The server output: see torirspack_server.h for the format.
 */
#include "mem/torirs_mem.h"
#include "torirspack_server.h"

#include "cachepack.h"
#include "../torirsserver/torirs_pack_inputs.h"
#include "cp_incremental.h"
#include "cp_prevbuild.h"
#include "cp_records.h"

#include "archive.h"
#include "dat2disk.h"
#include "filelist.h"
#include "reference_table.h"
#include "rscache_presence.h"
#include "tool_posix_compat.h"

#include <assert.h>
#include <limits.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

/* The server section, records, id lists and the dat2 readers are
 * torirspack_format.c's, which the game server links too. */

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
    /* `all` is recorded as the types it meant to this build, so a client built
     * with more wide forms cannot read the same word as a different set. */
    if( wide->all )
        at += (size_t)RSCache_WideName(RSCACHE_WIDE_ALL, out + at, out_size - at);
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
    char err[1600];

    if( TorirsPack_StampLoadClient(client_dir, stamp, actual_crc, err, sizeof(err)) )
        return 1;
    fprintf(stderr, "torirspack: %s\n", err);
    return 0;
}

int
TorirsPack_StampReadServer(
    const char* server_dir,
    struct RSCache_PackStamp* stamp)
{
    char err[1600];

    if( TorirsPack_StampLoadServer(server_dir, stamp, err, sizeof(err)) )
        return 1;
    fprintf(stderr, "torirspack: %s\n", err);
    return 0;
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
    /* The build service's server (TorirsPack_ServerReset): the lists are the
     * previous build's, not gathered again (`clean`), and its files were laid
     * out from them (`built`): neither is done again, and its group is the
     * previous generation's (inherited). */
    int clean;
    int built;
};

struct TorirsPack_Server
{
    /* Indexes not written (TorirsPack_ServerSkipIndexes), one bit each. */
    uint64_t skip_indexes;
    /* The previous generation's server half (TorirsPack_ServerPrevious): a
     * group it holds byte for byte is not written. NULL: none. */
    struct RSCache_Dat2Disk* previous_disk;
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
    /* The records state no server key of their own (cachepack's
     * CP_Ctx.server_keys_optional): a type with a register and no `[default]`
     * block gets the register's defaults as its `[default]`, a record with
     * no section. */
    int default_when_unstated;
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
    /* Named groups whose files a caller supplies (TorirsPack_ServerGroup):
     * `names`, `inputs`, `engine_ids` and the mapspawns index's two.
     * Borrowed. */
    /* The scripts that moved (TorirsPack_ServerScriptsMoved), ascending; the
     * scripts index inherits every other script's group. */
    int scripts_moved_known;
    int32_t* scripts_moved;
    int scripts_moved_count;
    /* The types' lists hold the previous build's gathering (a server kept
     * between builds, TorirsPack_ServerReset): it is neither read back nor,
     * for a type taken whole, copied. */
    int lists_held;
    /* TorirsPack_ServerGathered: what a previous build gathered, read back
     * instead of gathering (NULL: gather). */
    const char* gathered_from;
    int gathered_reused;
    /* TorirsPack_ServerGatheredFromBytes: those bytes are the previous
     * gathering in place of the files named above. Borrowed. */
    const uint8_t* gathered_bytes;
    size_t gathered_bytes_size;
    /* TorirsPack_ServerGatheredTypes: the previous gathering, type by type. */
    const char* gathered_types_from;
    int gathered_common;
    struct CP_ReadSet* gathered_common_reads;
    int gathered_taken;
    /* Types gathered record by record (cp_records.h). */
    int gathered_delta;
    /* TorirsPack_ServerReuseScripts: the previous server cache, and the inputs
     * whose bytes it vouched for (a script blob vouched for keeps its
     * previous compressed group). */
    const struct TorirsPackInputs* reuse_inputs;
    char reuse_dir[1200];
    struct RSCache_Dat2Disk* reuse_disk;
    int reuse_tried;
    long scripts_reused;
    int extra_count;
    struct ts_extra
    {
        const char* name;
        int file_count;
        const uint32_t* ids;
        const uint8_t* const* data;
        const uint32_t* sizes;
    } extras[8];
};

int
TorirsPack_ServerGroup(
    struct TorirsPack_Server* server,
    const char* name,
    int file_count,
    const uint32_t* ids,
    const uint8_t* const* data,
    const uint32_t* sizes)
{
    struct ts_extra* extra;

    assert(server);
    assert(name);
    assert(file_count > 0);
    assert(ids);
    assert(data);
    assert(sizes);
    assert(server->extra_count < (int)(sizeof(server->extras) / sizeof(server->extras[0])));
    for( int e = 0; e < server->extra_count; e++ )
        assert(strcmp(server->extras[e].name, name) != 0);
    for( int f = 1; f < file_count; f++ )
    {
        if( ids[f] <= ids[f - 1] )
        {
            fprintf(stderr, "torirspack: group %s: file ids do not ascend\n", name);
            return 0;
        }
    }
    extra = &server->extras[server->extra_count++];
    extra->name = name;
    extra->file_count = file_count;
    extra->ids = ids;
    extra->data = data;
    extra->sizes = sizes;
    return 1;
}

static const struct ts_extra*
ts_extra_named(
    const struct TorirsPack_Server* server,
    const char* name)
{
    for( int e = 0; e < server->extra_count; e++ )
    {
        if( strcmp(server->extras[e].name, name) == 0 )
            return &server->extras[e];
    }
    return NULL;
}

struct TorirsPack_Server*
TorirsPack_ServerNew(
    const struct RSCache_PackRevConfig* config,
    int output)
{
    struct TorirsPack_Server* server = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*server));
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
    server->types = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)capacity + 1, sizeof(*server->types));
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
        ToriMem_Free(ToriMem_ServerContent(), list->items[i].name);
        ToriMem_Free(ToriMem_ServerContent(), list->items[i].data);
    }
    ToriMem_Free(ToriMem_ServerContent(), list->items);
    memset(list, 0, sizeof(*list));
}

static void
ts_type_files_free(struct ts_type* t)
{
    for( int f = 0; f < t->file_count; f++ )
        ToriMem_Free(ToriMem_ServerContent(), t->files[f]);
    ToriMem_Free(ToriMem_ServerContent(), t->files);
    ToriMem_Free(ToriMem_ServerContent(), t->file_ids);
    ToriMem_Free(ToriMem_ServerContent(), t->file_sizes);
    ToriMem_Free(ToriMem_ServerContent(), t->client_ids);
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
    RSCache_Dat2DiskFree(server->previous_disk);
    for( int t = 0; t < server->type_count; t++ )
    {
        ts_list_free(&server->types[t].bodies);
        ts_list_free(&server->types[t].bands);
        ToriMem_Free(ToriMem_ServerContent(), server->types[t].default_section);
        ToriMem_Free(ToriMem_ServerContent(), server->types[t].register_text);
        ToriMem_Free(ToriMem_ServerContent(), server->types[t].reg);
        ts_type_files_free(&server->types[t]);
    }
    ToriMem_Free(ToriMem_ServerContent(), server->types);
    ToriMem_Free(ToriMem_ServerContent(), server->scripts_moved);
    ToriMem_Free(ToriMem_ServerContent(), server->client_id_groups);
    ToriMem_Free(ToriMem_ServerContent(), server->register_groups);
    ToriMem_Free(ToriMem_ServerContent(), server->scripts_dir);
    ToriMem_Free(ToriMem_ServerContent(), server->scripts_dbg);
    ToriMem_Free(ToriMem_ServerContent(), server->blob);
    if( server->reuse_disk )
        RSCache_Dat2DiskFree(server->reuse_disk);
    ToriMem_Free(ToriMem_ServerContent(), server);
}

void
TorirsPack_ServerReset(struct TorirsPack_Server* server)
{
    assert(server);
    RSCache_Dat2DiskFree(server->previous_disk);
    server->previous_disk = NULL;
    server->skip_indexes = 0;
    ToriMem_Free(ToriMem_ServerContent(), server->client_id_groups);
    server->client_id_groups = NULL;
    server->client_id_group_count = 0;
    ToriMem_Free(ToriMem_ServerContent(), server->register_groups);
    server->register_groups = NULL;
    server->register_group_count = 0;
    ToriMem_Free(ToriMem_ServerContent(), server->scripts_dir);
    server->scripts_dir = NULL;
    ToriMem_Free(ToriMem_ServerContent(), server->scripts_dbg);
    server->scripts_dbg = NULL;
    server->scripts_dbg_size = 0;
    server->scripts_index = NULL;
    server->scripts_file_count = 0;
    server->scripts_written = 0;
    ToriMem_Free(ToriMem_ServerContent(), server->blob);
    server->blob = NULL;
    server->extra_count = 0;
    server->gathered_from = NULL;
    server->gathered_reused = 0;
    server->gathered_bytes = NULL;
    server->gathered_bytes_size = 0;
    server->gathered_types_from = NULL;
    server->gathered_common = 0;
    server->gathered_common_reads = NULL;
    server->gathered_taken = 0;
    server->gathered_delta = 0;
    server->reuse_inputs = NULL;
    server->reuse_dir[0] = '\0';
    if( server->reuse_disk )
        RSCache_Dat2DiskFree(server->reuse_disk);
    server->reuse_disk = NULL;
    server->reuse_tried = 0;
    server->scripts_reused = 0;
    ToriMem_Free(ToriMem_ServerContent(), server->scripts_moved);
    server->scripts_moved = NULL;
    server->scripts_moved_count = 0;
    server->scripts_moved_known = 0;
    for( int t = 0; t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];

        /* The registers are read again with the records' check. */
        ToriMem_Free(ToriMem_ServerContent(), type->register_text);
        type->register_text = NULL;
        type->register_size = 0;
        ToriMem_Free(ToriMem_ServerContent(), type->reg);
        type->reg = NULL;
        type->clean = 0;
    }
    server->lists_held = 1;
}

/* A server's gathered lists without the server (whose types point into a
 * layout about to be freed): by type name. */
struct TorirsPack_Held
{
    int count;
    struct
    {
        char* name;
        struct ts_list bodies;
        struct ts_list bands;
        int has_default;
        uint8_t* default_section;
        uint32_t default_size;
    } * types;
};

struct TorirsPack_Held*
TorirsPack_ServerRelease(struct TorirsPack_Server* server)
{
    struct TorirsPack_Held* held;

    if( !server )
        return NULL;
    held = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*held));
    assert(held);
    held->types = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)server->type_count + 1, sizeof(*held->types));
    assert(held->types);
    for( int t = 0; t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];

        if( !server->lists_held || !type->records )
            continue;
        held->types[held->count].name = ToriMem_Strdup(ToriMem_ServerContent(), type->layout->name);
        assert(held->types[held->count].name);
        held->types[held->count].bodies = type->bodies;
        held->types[held->count].bands = type->bands;
        held->types[held->count].has_default = type->has_default;
        held->types[held->count].default_section = type->default_section;
        held->types[held->count].default_size = type->default_size;
        memset(&type->bodies, 0, sizeof(type->bodies));
        memset(&type->bands, 0, sizeof(type->bands));
        type->default_section = NULL;
        type->default_size = 0;
        type->has_default = 0;
        held->count++;
    }
    TorirsPack_ServerFree(server);
    return held;
}

void
TorirsPack_HeldFree(struct TorirsPack_Held* held)
{
    if( !held )
        return;
    for( int i = 0; i < held->count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), held->types[i].name);
        ts_list_free(&held->types[i].bodies);
        ts_list_free(&held->types[i].bands);
        ToriMem_Free(ToriMem_ServerContent(), held->types[i].default_section);
    }
    ToriMem_Free(ToriMem_ServerContent(), held->types);
    ToriMem_Free(ToriMem_ServerContent(), held);
}

void
TorirsPack_ServerTake(
    struct TorirsPack_Server* server,
    struct TorirsPack_Held* held)
{
    assert(server);
    assert(held);
    for( int t = 0; t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];

        for( int k = 0; k < held->count; k++ )
        {
            if( !held->types[k].name || strcmp(held->types[k].name, type->layout->name) != 0 )
                continue;
            type->bodies = held->types[k].bodies;
            type->bands = held->types[k].bands;
            type->has_default = held->types[k].has_default;
            type->default_section = held->types[k].default_section;
            type->default_size = held->types[k].default_size;
            memset(&held->types[k].bodies, 0, sizeof(held->types[k].bodies));
            memset(&held->types[k].bands, 0, sizeof(held->types[k].bands));
            held->types[k].default_section = NULL;
            break;
        }
    }
    server->lists_held = 1;
    TorirsPack_HeldFree(held);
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
        list->items = ToriMem_Realloc(
            ToriMem_ServerContent(), list->items, (size_t)list->capacity * sizeof(*list->items));
        assert(list->items);
    }
    list->items[list->count].id = id;
    list->items[list->count].name = ToriMem_Strdup(ToriMem_ServerContent(), name);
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
    copy = ToriMem_Alloc(ToriMem_ServerContent(), size);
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
    section = ToriMem_Alloc(ToriMem_ServerContent(), bound);
    assert(section);
    size = TorirsPack_SectionEncode(reg, record, section, bound);
    if( id < 0 )
    {
        assert(!t->has_default);
        t->has_default = 1;
        t->default_section = size ? section : NULL;
        t->default_size = size;
        if( !size )
            ToriMem_Free(ToriMem_ServerContent(), section);
        return 1;
    }
    if( size == 0 )
    {
        /* A band with no stated field is no section: the record is its client
         * body alone, as a record the band never named. */
        ToriMem_Free(ToriMem_ServerContent(), section);
        return 1;
    }
    ts_list_add(&t->bands, (uint32_t)id, name, section, size);
    return 1;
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
    t->reg = ToriMem_Alloc(ToriMem_ServerContent(), sizeof(*t->reg));
    assert(t->reg);
    RSCache_RegisterParse(t->reg, type, text ? text : "", size);
    if( t->reg->rejected || (t->reg->band_count > 0 && RSCache_RegisterCheck(t->reg) != 0) )
    {
        fprintf(stderr, "torirspack: fields/%s.ini is not a register a reader can use\n", type);
        ToriMem_Free(ToriMem_ServerContent(), t->reg);
        t->reg = NULL;
        return 0;
    }
    t->register_text = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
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
    *out = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
    assert(*out);
    if( fread(*out, 1, (size_t)size, file) != (size_t)size )
    {
        fprintf(stderr, "torirspack: %s: short read\n", path);
        fclose(file);
        ToriMem_Free(ToriMem_ServerContent(), *out);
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
    *out = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
    assert(*out);
    if( size > 0 && fread(*out, 1, (size_t)size, file) != (size_t)size )
    {
        fclose(file);
        ToriMem_Free(ToriMem_ServerContent(), *out);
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
        ToriMem_Free(ToriMem_ServerContent(), info);
        return 0;
    }
    memcpy(server->scripts_info, info, TORIRSPACK_SCRIPTS_INFO_SIZE);
    ToriMem_Free(ToriMem_ServerContent(), info);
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
    server->scripts_dir = ToriMem_Strdup(ToriMem_ServerContent(), dir);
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

/* The index the packer's fixed groups (the stamp first) live in. */
static int
index_is_server_only(const struct RSCache_PackRevIndex* index)
{
    assert(index);
    for( int g = 0; g < index->group_count; g++ )
    {
        if( strcmp(index->groups[g].name, TORIRSPACK_GROUP_STAMP) == 0 )
            return 1;
    }
    return 0;
}

/* ---- the gathering, kept for the next build ---------------------------------- */

#define TS_GATHERED_MAGIC "TRPGATH1"

/* The gathering's bytes go to a file (`<state>.gathered`) or, for the build
 * service, to memory (TorirsPack_ServerGatheredBytes): the same bytes either
 * way, read back by the same code. */
struct ts_io
{
    FILE* f;
    uint8_t* data;
    size_t size;
    size_t capacity;
    size_t at;
};

static int
io_put(
    struct ts_io* io,
    const void* p,
    size_t n)
{
    if( n == 0 )
        return 1;
    if( io->f )
        return fwrite(p, 1, n, io->f) == n;
    if( io->size + n > io->capacity )
    {
        while( io->size + n > io->capacity )
            io->capacity = io->capacity ? io->capacity * 2 : (size_t)1 << 20;
        io->data = ToriMem_Realloc(ToriMem_ServerContent(), io->data, io->capacity);
        assert(io->data);
    }
    memcpy(io->data + io->size, p, n);
    io->size += n;
    return 1;
}

static int
io_get(
    struct ts_io* io,
    void* p,
    size_t n)
{
    if( n == 0 )
        return 1;
    if( io->f )
        return fread(p, 1, n, io->f) == n;
    if( io->size - io->at < n )
        return 0;
    memcpy(p, io->data + io->at, n);
    io->at += n;
    return 1;
}

/* A source to read: the kept bytes when there are some, else the file. */
static int
io_open_read(
    struct ts_io* io,
    const struct TorirsPack_Server* server,
    const char* path)
{
    memset(io, 0, sizeof(*io));
    if( server->gathered_bytes )
    {
        io->data = (uint8_t*)server->gathered_bytes;
        io->size = server->gathered_bytes_size;
        return 1;
    }
    io->f = fopen(path, "rb");
    return io->f != NULL;
}

static void
io_close_read(struct ts_io* io)
{
    if( io->f )
        fclose(io->f);
    memset(io, 0, sizeof(*io));
}

static int
gathered_write_list(
    struct ts_io* f,
    const struct ts_list* list)
{
    uint32_t count = (uint32_t)list->count;
    int ok = io_put(f, &count, sizeof(count));

    for( int i = 0; ok && i < list->count; i++ )
    {
        const struct ts_entry* e = &list->items[i];
        uint32_t name = (uint32_t)strlen(e->name);

        ok = io_put(f, &e->id, sizeof(e->id)) && io_put(f, &name, sizeof(name)) && io_put(f, e->name, name) &&
             io_put(f, &e->size, sizeof(e->size)) && io_put(f, e->data, e->size);
    }
    return ok;
}

static int
gathered_read_list(
    struct ts_io* f,
    struct ts_list* list)
{
    uint32_t count = 0;
    int ok = io_get(f, &count, sizeof(count)) && count < 0x1000000u;

    for( uint32_t i = 0; ok && i < count; i++ )
    {
        uint32_t id = 0;
        uint32_t name_length = 0;
        uint32_t size = 0;
        char name[1024];
        uint8_t* data = NULL;

        ok = io_get(f, &id, sizeof(id)) && io_get(f, &name_length, sizeof(name_length)) &&
             name_length < sizeof(name) && io_get(f, name, name_length) && io_get(f, &size, sizeof(size)) &&
             size < 0x10000000u;
        if( !ok )
            break;
        name[name_length] = '\0';
        data = ToriMem_Alloc(ToriMem_ServerContent(), size ? size : 1);
        assert(data);
        ok = io_get(f, data, size);
        if( !ok )
        {
            ToriMem_Free(ToriMem_ServerContent(), data);
            break;
        }
        ts_list_add(list, id, name, data, size);
    }
    return ok;
}

static int
gathered_put(
    const struct TorirsPack_Server* server,
    struct ts_io* f)
{
    int ok = io_put(f, TS_GATHERED_MAGIC, 8) && io_put(f, &server->type_count, sizeof(server->type_count));

    for( int t = 0; ok && t < server->type_count; t++ )
    {
        const struct ts_type* type = &server->types[t];
        uint32_t name = (uint32_t)strlen(type->layout->name);
        int32_t records = type->records;

        ok = io_put(f, &name, sizeof(name)) && io_put(f, type->layout->name, name) &&
             io_put(f, &records, sizeof(records));
        if( !ok || !records )
            continue;
        ok = gathered_write_list(f, &type->bodies) && gathered_write_list(f, &type->bands) &&
             io_put(f, &type->has_default, sizeof(type->has_default)) &&
             io_put(f, &type->default_size, sizeof(type->default_size)) &&
             io_put(f, type->default_section, type->default_size);
    }
    return ok;
}

void
TorirsPack_ServerGatheredBytes(
    const struct TorirsPack_Server* server,
    uint8_t** out_data,
    size_t* out_size)
{
    struct ts_io io;
    int ok;

    assert(server);
    assert(out_data);
    assert(out_size);
    memset(&io, 0, sizeof(io));
    ok = gathered_put(server, &io);
    assert(ok);
    (void)ok;
    *out_data = io.data;
    *out_size = io.size;
}

void
TorirsPack_ServerGatheredFromBytes(
    struct TorirsPack_Server* server,
    const uint8_t* data,
    size_t size)
{
    assert(server);
    assert(data);
    server->gathered_bytes = data;
    server->gathered_bytes_size = size;
}

int
TorirsPack_ServerGatheredWrite(
    const struct TorirsPack_Server* server,
    const char* path)
{
    char temporary[1300];
    struct ts_io io;
    int ok;

    assert(server);
    assert(path);
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    memset(&io, 0, sizeof(io));
    io.f = fopen(temporary, "wb");
    ok = io.f != NULL && gathered_put(server, &io);
    if( io.f && fclose(io.f) != 0 )
        ok = 0;
    remove(path);
    if( ok && rename(temporary, path) != 0 )
        ok = 0;
    if( !ok )
        remove(temporary);
    return ok;
}

/* `path` (TorirsPack_ServerGatheredWrite's) into the types the gathering's
 * first half marked (records, registers). 1, or 0 with nothing kept: the
 * caller gathers. */
static int
gathered_read(
    struct TorirsPack_Server* server,
    const char* path)
{
    char magic[8];
    int type_count = 0;
    struct ts_io io;
    struct ts_io* f = &io;
    int ok = io_open_read(&io, server, path) && io_get(f, magic, 8) &&
             memcmp(magic, TS_GATHERED_MAGIC, 8) == 0 && io_get(f, &type_count, sizeof(type_count)) &&
             type_count == server->type_count;

    for( int t = 0; ok && t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];
        uint32_t name_length = 0;
        char name[256];
        int32_t records = 0;

        ok = io_get(f, &name_length, sizeof(name_length)) && name_length < sizeof(name) &&
             io_get(f, name, name_length) && io_get(f, &records, sizeof(records));
        if( !ok )
            break;
        name[name_length] = '\0';
        ok = strcmp(name, type->layout->name) == 0 && records == type->records;
        if( !ok || !records )
            continue;
        ok = gathered_read_list(f, &type->bodies) && gathered_read_list(f, &type->bands) &&
             io_get(f, &type->has_default, sizeof(type->has_default)) &&
             io_get(f, &type->default_size, sizeof(type->default_size)) && type->default_size < 0x10000000u;
        if( ok && type->default_size )
        {
            type->default_section = ToriMem_Alloc(ToriMem_ServerContent(), type->default_size);
            assert(type->default_section);
            ok = io_get(f, type->default_section, type->default_size);
        }
    }
    io_close_read(&io);
    if( !ok )
    {
        for( int t = 0; t < server->type_count; t++ )
        {
            ts_list_free(&server->types[t].bodies);
            ts_list_free(&server->types[t].bands);
            ToriMem_Free(ToriMem_ServerContent(), server->types[t].default_section);
            server->types[t].default_section = NULL;
            server->types[t].default_size = 0;
            server->types[t].has_default = 0;
        }
    }
    return ok;
}

/* `path` (TorirsPack_ServerGatheredWrite's), each type's lists into
 * `saved[t]` (`present[t]` 1) for the types whose name and records flag are
 * this output's. 1 read; 0: nothing kept. */
static int
gathered_read_types(
    const struct TorirsPack_Server* server,
    const char* path,
    struct ts_type* saved,
    uint8_t* present)
{
    char magic[8];
    int type_count = 0;
    struct ts_io io;
    struct ts_io* f = &io;
    int ok = io_open_read(&io, server, path) && io_get(f, magic, 8) &&
             memcmp(magic, TS_GATHERED_MAGIC, 8) == 0 && io_get(f, &type_count, sizeof(type_count)) &&
             type_count == server->type_count;

    for( int t = 0; ok && t < server->type_count; t++ )
    {
        uint32_t name_length = 0;
        char name[256];
        int32_t records = 0;

        ok = io_get(f, &name_length, sizeof(name_length)) && name_length < sizeof(name) &&
             io_get(f, name, name_length) && io_get(f, &records, sizeof(records));
        if( !ok )
            break;
        name[name_length] = '\0';
        ok = strcmp(name, server->types[t].layout->name) == 0;
        if( !ok || !records )
            continue;
        ok = gathered_read_list(f, &saved[t].bodies) && gathered_read_list(f, &saved[t].bands) &&
             io_get(f, &saved[t].has_default, sizeof(saved[t].has_default)) &&
             io_get(f, &saved[t].default_size, sizeof(saved[t].default_size)) &&
             saved[t].default_size < 0x10000000u;
        if( ok && saved[t].default_size )
        {
            saved[t].default_section = ToriMem_Alloc(ToriMem_ServerContent(), saved[t].default_size);
            assert(saved[t].default_section);
            ok = io_get(f, saved[t].default_section, saved[t].default_size);
        }
        present[t] = (uint8_t)ok;
    }
    io_close_read(&io);
    return ok;
}

void
TorirsPack_ServerGatheredTypes(
    struct TorirsPack_Server* server,
    const char* path,
    int common,
    struct CP_ReadSet* common_reads)
{
    assert(server);
    assert(common_reads);
    server->gathered_types_from = path;
    server->gathered_common = common;
    server->gathered_common_reads = common_reads;
}

int
TorirsPack_ServerGatheredTaken(const struct TorirsPack_Server* server)
{
    assert(server);
    return server->gathered_taken + server->gathered_delta;
}

/* The previous gathering's entries of the records this one did not gather
 * again, moved onto `to` (cp_records.h). */
static void
ts_list_take_unplanned(
    struct ts_list* to,
    struct ts_list* from,
    int cp,
    int copy)
{
    for( int i = 0; i < from->count; i++ )
    {
        struct ts_entry* e = &from->items[i];

        if( cp_records_planned(cp, e->name) )
            continue;
        if( to->count == to->capacity )
        {
            to->capacity = to->capacity ? to->capacity * 2 : 256;
            to->items = ToriMem_Realloc(ToriMem_ServerContent(), to->items, (size_t)to->capacity * sizeof(*to->items));
            assert(to->items);
        }
        to->items[to->count] = *e;
        if( copy )
        {
            to->items[to->count].name = ToriMem_Strdup(ToriMem_ServerContent(), e->name);
            assert(to->items[to->count].name);
            to->items[to->count].data = ToriMem_Alloc(ToriMem_ServerContent(), e->size ? e->size : 1);
            assert(to->items[to->count].data);
            memcpy(to->items[to->count].data, e->data, e->size);
        }
        else
        {
            e->name = NULL;
            e->data = NULL;
        }
        to->count++;
    }
}

void
TorirsPack_ServerGathered(
    struct TorirsPack_Server* server,
    const char* path)
{
    assert(server);
    server->gathered_from = path;
}

int
TorirsPack_ServerGatheredReused(const struct TorirsPack_Server* server)
{
    assert(server);
    return server->gathered_reused;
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
    struct ts_type* saved = NULL;
    uint8_t* present = NULL;

    assert(server);
    assert(ctx);
    server->default_when_unstated = ctx->server_keys_optional;
    for( int t = 0; t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];
        int cp = cp_type_by_name(type->layout->name);

        if( cp < 0 )
            continue; /* a name table */
        /* The server-only index holds name tables, never records, and one
         * may share a config type's name: a revision with no config group
         * for it (OS1 has no hitmark configs) states its names there. */
        if( index_is_server_only(type->index) )
            continue;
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
        /* `[sources] registers`, when the content holds none of its own. */
        r = read_register_file(ctx->fields_root[0] ? ctx->fields_root : ctx->srcdir,
                               type->layout->name, &text, &size);
        if( r < 0 )
            ok = 0;
        else if( r > 0 )
        {
            if( !TorirsPack_ServerAddRegister(server, type->layout->name, text, size) )
                ok = 0;
            ToriMem_Free(ToriMem_ServerContent(), text);
        }
    }
    if( !ok )
        return 0;

    /* The previous build's gathering, when its inputs did not move: the
     * bodies, bands and defaults it handed the sink, byte for byte. */
    if( server->gathered_from && server->lists_held )
    {
        /* Held from the previous build, and nothing it read moved. */
        for( int t = 0; t < server->type_count; t++ )
            server->types[t].clean = 1;
        server->gathered_reused = 1;
        printf("Gathered records: the previous build's, held\n");
        return 1;
    }
    if( server->gathered_from )
    {
        if( gathered_read(server, server->gathered_from) )
        {
            server->gathered_reused = 1;
            printf("Gathered records taken from %s\n", server->gathered_from);
            return 1;
        }
        printf("torirspack: %s does not read back: gathering\n", server->gathered_from);
    }
    /* Held lists the gathering does not take whole: each type's are the
     * previous gathering of it (type by type below), or nothing. */
    if( server->lists_held && !(server->gathered_common_reads && ctx->prevbuild) )
    {
        for( int t = 0; t < server->type_count; t++ )
        {
            ts_list_free(&server->types[t].bodies);
            ts_list_free(&server->types[t].bands);
            ToriMem_Free(ToriMem_ServerContent(), server->types[t].default_section);
            server->types[t].default_section = NULL;
            server->types[t].default_size = 0;
            server->types[t].has_default = 0;
        }
    }
    memset(&sink, 0, sizeof(sink));
    sink.user = server;
    sink.body = sink_body;
    sink.band = sink_band;
    unresolved_before = ctx->warn_unresolved_name;
    cp_server_sink_set(&sink);
    /* A following build whose gathering moved: the previous one type by
     * type, each type taken when its own unit is the same (cp_incremental.h,
     * CP_TypeRecord) and gathered and recorded otherwise. */
    if( server->gathered_common_reads && ctx->prevbuild )
    {
        saved = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)server->type_count + 1, sizeof(*saved));
        present = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)server->type_count + 1, 1);
        assert(saved);
        assert(present);
        if( server->lists_held )
        {
            /* The held lists are the previous gathering: moved aside, taken
             * back for a type that did not move, given back on a failure. */
            for( int t = 0; t < server->type_count; t++ )
            {
                struct ts_type* type = &server->types[t];

                saved[t].bodies = type->bodies;
                saved[t].bands = type->bands;
                saved[t].has_default = type->has_default;
                saved[t].default_section = type->default_section;
                saved[t].default_size = type->default_size;
                memset(&type->bodies, 0, sizeof(type->bodies));
                memset(&type->bands, 0, sizeof(type->bands));
                type->has_default = 0;
                type->default_section = NULL;
                type->default_size = 0;
                present[t] = (uint8_t)(server->gathered_common && type->records);
            }
        }
        else if( !server->gathered_common || !server->gathered_types_from ||
                 !gathered_read_types(server, server->gathered_types_from, saved, present) )
            memset(present, 0, (size_t)server->type_count);
    }
    printf("Gathering the server records from %s\n", ctx->srcdir);
    for( int t = 0; t < server->type_count && ok; t++ )
    {
        struct ts_type* type = &server->types[t];
        int total = 0;
        int cp = cp_type_by_name(type->layout->name);
        int before = membership_errors;

        if( !type->records )
            continue;
        if( saved )
        {
            const struct CP_Unit* u =
                cp_prevbuild_previous_unit(ctx->prevbuild, CP_UNIT_GROUP, -2, cp);

            if( present[t] && u && type->bodies.count == 0 && type->bands.count == 0 &&
                !type->has_default && cp_type_unit_records_same(u, type->layout, server->bit) &&
                cp_read_set_same(&u->reads) )
            {
                type->bodies = saved[t].bodies;
                type->bands = saved[t].bands;
                type->has_default = saved[t].has_default;
                type->default_section = saved[t].default_section;
                type->default_size = saved[t].default_size;
                memset(&saved[t], 0, sizeof(saved[t]));
                type->clean = 1;
                membership_errors += cp_type_unit_replay(ctx, u);
                cp_prevbuild_unit_put(ctx->prevbuild, CP_UNIT_GROUP, -2, cp, &u->reads);
                server->gathered_taken++;
                records += type->bodies.count;
                continue;
            }
        }
        if( saved )
        {
            struct CP_TypeRecord record;
            struct CP_ReadSet own;
            struct CP_ReadSet other;
            int others_before[64];
            int moved = 0;
            const struct CP_Unit* u =
                present[t] ? cp_prevbuild_previous_unit(ctx->prevbuild, CP_UNIT_GROUP, -2, cp) : NULL;
            int delta;

            /* A type's half lands in its own lists only: kept to that, the
             * lists of one type are its gathering alone. */
            for( int k = 0; k < server->type_count && k < 64; k++ )
                others_before[k] = server->types[k].bodies.count + server->types[k].bands.count;
            memset(&own, 0, sizeof(own));
            memset(&other, 0, sizeof(other));
            /* Its unit the same but for its own record files and names: the
             * records that moved are gathered, the rest taken (cp_records.h). */
            cp_records_want(ctx, cp, u);
            cp_type_record_begin(&record, ctx, cp, type->layout, server->bit);
            if( cp_server_pack_type(ctx, (enum CP_TypeId)cp, "", &total, &membership_errors) < 0 )
            {
                fprintf(stderr, "torirspack: %s: the server half did not pack (see above)\n",
                        type->layout->name);
                ok = 0;
            }
            delta = ok && cp_records_was_delta(cp);
            if( delta )
            {
                /* `[default]` was gathered again with the planned records. */
                ts_list_take_unplanned(&type->bodies, &saved[t].bodies, cp, server->lists_held);
                ts_list_take_unplanned(&type->bands, &saved[t].bands, cp, server->lists_held);
                server->gathered_delta++;
            }
            cp_type_record_end(&record, membership_errors - before, &own, &other);
            if( delta )
                cp_records_carry_reads(u, &own);
            for( int k = 0; k < server->type_count && k < 64; k++ )
                moved |= k != t && others_before[k] != server->types[k].bodies.count +
                                                           server->types[k].bands.count;
            assert(server->type_count <= 64);
            assert(!moved);
            for( int r = 0; r < other.count; r++ )
                cp_read_set_add(server->gathered_common_reads, &other.reads[r]);
            cp_prevbuild_unit_put(ctx->prevbuild, CP_UNIT_GROUP, -2, cp, &own);
            cp_read_set_free(&own);
            cp_read_set_free(&other);
        }
        else if( cp_server_pack_type(ctx, (enum CP_TypeId)cp, "", &total, &membership_errors) < 0 )
        {
            fprintf(stderr, "torirspack: %s: the server half did not pack (see above)\n",
                    type->layout->name);
            ok = 0;
        }
        records += type->bodies.count;
    }
    cp_server_sink_set(NULL);
    if( saved )
    {
        /* A failure with held lists gives each type back what it held. */
        if( !ok && server->lists_held )
        {
            for( int t = 0; t < server->type_count; t++ )
            {
                struct ts_type* type = &server->types[t];

                if( !saved[t].bodies.items && !saved[t].bands.items && !saved[t].default_section )
                    continue;
                ts_list_free(&type->bodies);
                ts_list_free(&type->bands);
                ToriMem_Free(ToriMem_ServerContent(), type->default_section);
                type->bodies = saved[t].bodies;
                type->bands = saved[t].bands;
                type->has_default = saved[t].has_default;
                type->default_section = saved[t].default_section;
                type->default_size = saved[t].default_size;
                memset(&saved[t], 0, sizeof(saved[t]));
            }
        }
        for( int t = 0; t < server->type_count; t++ )
        {
            ts_list_free(&saved[t].bodies);
            ts_list_free(&saved[t].bands);
            ToriMem_Free(ToriMem_ServerContent(), saved[t].default_section);
        }
        ToriMem_Free(ToriMem_ServerContent(), saved);
        ToriMem_Free(ToriMem_ServerContent(), present);
    }
    if( server->gathered_taken )
        printf("torirspack: %d type(s) of the gathering taken from %s\n", server->gathered_taken,
               server->gathered_types_from);
    if( !ok )
        return 0;
    printf("Gathered %d client body(ies); %d unresolved name(s), %d membership error(s)\n",
           records, ctx->warn_unresolved_name - unresolved_before, membership_errors);
    /* today's `pack --server-only` verdicts, in its order */
    if( membership_errors )
        printf("Membership: %d record(s) state a server field pack/<rev>/<ns>.server does not "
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
    uint32_t* client = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)capacity * sizeof(*client));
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
    t->file_ids = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)capacity * sizeof(*t->file_ids));
    t->files = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)capacity, sizeof(*t->files));
    t->file_sizes = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)capacity * sizeof(*t->file_sizes));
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
    if( !t->has_default && t->reg && server->default_when_unstated )
    {
        /* Nothing states the type's `[default]`: the register's defaults,
         * which is the section that states no field. */
        t->has_default = 1;
        t->default_section = NULL;
        t->default_size = 0;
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
    /* A table names records (docs/PACK_REVCONFIG.md, "One id table per world
     * and type"): a name it lists with no block in any file the lists name
     * fails the pack, server-only names included (cachepack's client output
     * fails the client's the same way). */
    for( int i = 0; i < layout->record_count; i++ )
    {
        const struct RSCache_PackRevRecord* record = &layout->records[i];

        if( (record->outputs & server->bit) &&
            !bsearch(&record->id, t->file_ids, (size_t)t->file_count, sizeof(uint32_t),
                     id_order) )
        {
            listed++;
            build_error(errors, "%s [%s] (%u): %s line %d names it, and no file "
                                "pack/<world>/%s.packsources names states it",
                        layout->name, record->name, record->id,
                        layout->tables[record->table].path, record->line, layout->name);
        }
    }
    if( listed )
        build_error(errors, "%s: %d name(s) of the id tables with no record: delete the name or "
                            "state the record",
                    layout->name, listed);
    t->client_ids_size = 4 + 4 * (uint32_t)client_count;
    t->client_ids = ToriMem_Alloc(ToriMem_ServerContent(), t->client_ids_size);
    assert(t->client_ids);
    TorirsPack_IdsEncode(client, client_count, t->client_ids, t->client_ids_size);
    ToriMem_Free(ToriMem_ServerContent(), client);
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
    char want_real[PATH_MAX];

    snprintf(want, sizeof(want), "%s/%s", server->scripts_dir, TORIRSPACK_SCRIPTS_PACK);
    if( !realpath(want, want_real) )
    {
        build_error(errors, "%s: missing (sscompile writes it with the blobs)", want);
        return;
    }
    for( int i = 0; i < server->config->index_count && !server->scripts_index; i++ )
    {
        const struct RSCache_PackRevIndex* index = &server->config->indexes[i];

        for( int p = 0; p < index->pack_count; p++ )
        {
            char real[PATH_MAX];

            if( index->packs[p].output != server->output )
                continue;
            if( realpath(index->packs[p].path, real) && strcmp(real, want_real) == 0 )
                server->scripts_index = index;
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
    if( ts_extra_named(server, group->name) )
    {
        const struct ts_extra* extra = ts_extra_named(server, group->name);

        format->file_count = extra->file_count;
        format->file_ids = extra->ids;
        return 1;
    }
    return src_fail(err, group, "the server output has no source for group %s", group->name);
}

void
TorirsPack_ServerReuseScripts(
    struct TorirsPack_Server* server,
    const struct TorirsPackInputs* inputs,
    const char* previous_server)
{
    assert(server);
    assert(inputs);
    assert(previous_server);
    server->reuse_inputs = inputs;
    snprintf(server->reuse_dir, sizeof(server->reuse_dir), "%s", previous_server);
}

/*
 * A script's group taken whole from the previous server cache: when the input
 * manifest found its blob as the previous build recorded it (size and mtime,
 * the boot check's rule), that build packed these bytes into this group, and
 * its stored container is what packing them again writes. Other groups, and a
 * blob not vouched for, are packed from their files (src_file).
 */
static int
src_whole(
    void* ctx,
    const struct RSCache_PackBuildRef* ref,
    const struct RSCache_PackGroupFormat* format,
    struct RSCache_PackWhole* whole,
    struct RSCache_PackRevError* err)
{
    struct TorirsPack_Server* server = ((struct ts_source*)ctx)->server;
    const struct RSCache_PackRevGroup* group = ref->group;
    struct RSCache_Dat2DiskArchive* raw;
    char path[1300];
    size_t length = 0;

    (void)err;
    if( !server->reuse_inputs || !server->scripts_index || ref->index != server->scripts_index ||
        format->file_count != 1 )
        return 1;
    snprintf(path, sizeof(path), "%s/%s/%u", server->scripts_dir, TORIRSPACK_SCRIPTS_BLOBS,
             group->id);
    if( !TorirsPackInputs_Vouched(server->reuse_inputs, path) )
        return 1;
    if( !server->reuse_tried )
    {
        server->reuse_tried = 1;
        server->reuse_disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(server->reuse_dir);
    }
    if( !server->reuse_disk )
        return 1;
    raw = RSCache_Dat2DiskArchiveNewLoadRaw(server->reuse_disk, (int)ref->index->id,
                                            (int)group->id);
    if( !raw )
        return 1;
    if( raw->data_size < 9 ||
        !RSCache_ArchiveRawContainerLength((const uint8_t*)raw->data, (size_t)raw->data_size,
                                           &length) ||
        length != (size_t)raw->data_size )
    {
        RSCache_Dat2DiskArchiveFree(raw);
        return 1;
    }
    ToriMem_Free(ToriMem_ServerContent(), server->blob);
    server->blob = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)raw->data_size);
    assert(server->blob);
    memcpy(server->blob, raw->data, (size_t)raw->data_size);
    whole->data = server->blob;
    whole->size = (uint32_t)raw->data_size;
    whole->payload_size = server->blob[0] == RSCACHE_ARCHIVE_COMPRESSION_NONE
                              ? get32(server->blob + 1)
                              : get32(server->blob + 5);
    RSCache_Dat2DiskArchiveFree(raw);
    server->scripts_reused++;
    return 1;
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

        ToriMem_Free(ToriMem_ServerContent(), server->blob);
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
    if( ts_extra_named(server, group->name) )
    {
        const struct ts_extra* extra = ts_extra_named(server, group->name);

        for( int f = 0; f < extra->file_count; f++ )
        {
            if( extra->ids[f] == file_id )
            {
                *data = extra->data[f];
                *size = extra->sizes[f];
                return 1;
            }
        }
        return src_fail(err, group, "%s: no file %u", group->name, file_id);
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

/* TORIRSPACK_TIMES: each server index's share of the build. */
static void
ts_time(const char* what)
{
    static int on = -1;
    static double last;
    double t;

    if( on < 0 )
        on = getenv("TORIRSPACK_TIMES") != NULL;
    if( !on )
        return;
#if defined(_WIN32)
    t = (double)clock() / CLOCKS_PER_SEC;
#else
    {
        struct timespec now;

        clock_gettime(CLOCK_MONOTONIC, &now);
        t = (double)now.tv_sec + (double)now.tv_nsec / 1e9;
    }
#endif
    if( what && last > 0 )
        printf("torirspack: time:   server %s %.3f s\n", what, t - last);
    last = t;
}

static int
id32_order(
    const void* a,
    const void* b)
{
    int32_t x = *(const int32_t*)a;
    int32_t y = *(const int32_t*)b;

    return x < y ? -1 : x > y;
}

void
TorirsPack_ServerScriptsMoved(
    struct TorirsPack_Server* server,
    const int32_t* ids,
    int count)
{
    assert(server);
    assert(ids || count == 0);
    ToriMem_Free(ToriMem_ServerContent(), server->scripts_moved);
    server->scripts_moved = ToriMem_Alloc(ToriMem_ServerContent(), ((size_t)count + 1) * sizeof(int32_t));
    assert(server->scripts_moved);
    if( count )
        memcpy(server->scripts_moved, ids, (size_t)count * sizeof(int32_t));
    qsort(server->scripts_moved, (size_t)count, sizeof(int32_t), id32_order);
    server->scripts_moved_count = count;
    server->scripts_moved_known = 1;
}

/* A records group of a type neither gathered nor laid out again, a script the
 * compiler did not change: the previous generation's
 * (RSCache_PackSource.inherit). */
static int
src_inherit(
    void* ctx,
    const struct RSCache_PackBuildRef* ref)
{
    struct TorirsPack_Server* server = ((struct ts_source*)ctx)->server;
    struct ts_type* t;

    if( !server->previous_disk )
        return 0;
    if( server->scripts_index && ref->index == server->scripts_index )
    {
        int32_t id = (int32_t)ref->group->id;

        return server->scripts_moved_known &&
               !bsearch(&id, server->scripts_moved, (size_t)server->scripts_moved_count, sizeof(int32_t),
                        id32_order);
    }
    t = ts_type_of_group(server, ref->group);
    return t && t->records && t->clean && t->built;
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

    {
        static char what[64];

        ts_time(what[0] ? what : NULL);
        snprintf(what, sizeof(what), "index %u", index->id);
    }
    format->protocol = 7;
    format->named = !index_has_records(server, index);
    if( index->id < 64 && (server->skip_indexes & ((uint64_t)1 << index->id)) )
        format->skip = 1;
}

static const struct RSCache_ReferenceTable*
src_previous_table(
    void* ctx,
    const struct RSCache_PackRevIndex* index)
{
    struct TorirsPack_Server* server = ctx;

    if( !server->previous_disk || index->id >= RSCACHE_DAT2_DISK_TABLE_CAPACITY )
        return NULL;
    return RSCache_Dat2DiskReferenceTable(server->previous_disk, (int)index->id);
}

int
TorirsPack_ServerPrevious(
    struct TorirsPack_Server* server,
    const char* previous_dir)
{
    assert(server);
    assert(previous_dir);
    RSCache_Dat2DiskFree(server->previous_disk);
    server->previous_disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(previous_dir);
    return server->previous_disk != NULL;
}

void
TorirsPack_ServerSkipIndexes(
    struct TorirsPack_Server* server,
    uint64_t mask)
{
    assert(server);
    server->skip_indexes = mask;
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
    ts_time(NULL);
    ToriMem_Free(ToriMem_ServerContent(), server->client_id_groups);
    server->client_id_groups = ToriMem_Alloc(
        ToriMem_ServerContent(), ((size_t)server->type_count + 1) * sizeof(uint32_t));
    assert(server->client_id_groups);
    server->client_id_group_count = 0;
    for( int t = 0; t < server->type_count; t++ )
    {
        struct ts_type* type = &server->types[t];

        if( !type->records )
            continue;
        /* A clean type's files are the ones laid out from these lists. */
        if( !(type->clean && type->built) )
        {
            ts_type_files_free(type);
            ts_type_build(server, type, &errors);
            type->built = 1;
        }
        server->client_id_groups[server->client_id_group_count++] = type->group->id;
    }
    qsort(server->client_id_groups, (size_t)server->client_id_group_count, sizeof(uint32_t),
          id_order);
    ToriMem_Free(ToriMem_ServerContent(), server->register_groups);
    server->register_groups = ToriMem_Alloc(
        ToriMem_ServerContent(), ((size_t)server->type_count + 1) * sizeof(uint32_t));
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
    for( int e = 0; e < server->extra_count; e++ )
    {
        if( !ts_output_has_group(server, server->extras[e].name) )
            build_error(&errors, "the %s output lists no `%s` group to hold what the build "
                                 "gathered for it",
                        server->config->outputs[server->output].name, server->extras[e].name);
    }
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

    ts_time("records laid out");
    length = RSCache_PackStampWrite(stamp, server->stamp_text, sizeof(server->stamp_text));
    assert(length > 0 && (size_t)length < sizeof(server->stamp_text));
    server->stamp_size = (uint32_t)length;

    memset(&state, 0, sizeof(state));
    state.server = server;
    memset(&source, 0, sizeof(source));
    source.ctx = &state;
    source.open_group = src_open_group;
    source.group = src_whole;
    source.file = src_file;
    if( server->lists_held || server->scripts_moved_known )
        source.inherit = src_inherit;
    memset(&options, 0, sizeof(options));
    options.ctx = server;
    options.index_format = src_index_format;
    if( server->previous_disk )
        options.previous_table = src_previous_table;
    ok = RSCache_PackBuild(server->config, server->config->outputs[server->output].name, &source,
                           out_dir, &options, out_master_crc, err);
    ts_time("last index and the master index");
    if( ok && server->reuse_inputs )
        printf("torirspack: %ld script group(s) taken from %s\n", server->scripts_reused,
               server->reuse_dir);
    return ok;
}
