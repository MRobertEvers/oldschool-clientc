#include "cfgstore/cfgstore_disk.h"

#include "mem/torirs_mem.h"

#include <rscache.h>
#include "archive.h"
#include "3rd/bzip/bzip.h"
#include "dat2disk.h"
#include "datatypes/dat2_configs.h"
#include "filelist.h"
#include "reference_table.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <string.h>

/* The config groups the store holds, in CfgStore_Input's order. */
static const int k_config_kinds[] = {
    RSCACHE_DAT2_CONFIG_KIND_OBJECT, RSCACHE_DAT2_CONFIG_KIND_NPC,    RSCACHE_DAT2_CONFIG_KIND_LOCS,
    RSCACHE_DAT2_CONFIG_KIND_ENUM,   RSCACHE_DAT2_CONFIG_KIND_STRUCT, RSCACHE_DAT2_CONFIG_KIND_PARAMS,
    RSCACHE_DAT2_CONFIG_KIND_INV,    RSCACHE_DAT2_CONFIG_KIND_AREA,   RSCACHE_DAT2_CONFIG_KIND_DBROW,
    RSCACHE_DAT2_CONFIG_KIND_DBTABLE,
};
#define CONFIG_KINDS ((int)(sizeof(k_config_kinds) / sizeof(k_config_kinds[0])))

int
CfgStore_ConfigGroups(const int** out_groups)
{
    assert(out_groups);
    *out_groups = k_config_kinds;
    return CONFIG_KINDS;
}

int
CfgStore_ConfigGroupMayBeAbsent(int group)
{
    return group == RSCACHE_DAT2_CONFIG_KIND_STRUCT || group == RSCACHE_DAT2_CONFIG_KIND_AREA ||
           group == RSCACHE_DAT2_CONFIG_KIND_DBROW || group == RSCACHE_DAT2_CONFIG_KIND_DBTABLE;
}

/* ------------------------------------------------------------ containers --- */

/* What a container list owns: the disk's raw archives (ContainersRead), or
 * copies made by ContainersAdd. */
struct containers_owned
{
    struct RSCache_Dat2DiskArchive** archives; /* ContainersRead */
    uint8_t** bytes;                           /* ContainersAdd */
    int** ids;
    int count;
    int cap;
};

static struct containers_owned*
containers_owned_new(int cap)
{
    struct containers_owned* own = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*own));
    assert(own);
    assert(cap > 0);
    own->cap = cap;
    own->archives = ToriMem_Calloc(ToriMem_Assets(), (size_t)cap, sizeof(*own->archives));
    assert(own->archives);
    own->bytes = ToriMem_Calloc(ToriMem_Assets(), (size_t)cap, sizeof(*own->bytes));
    assert(own->bytes);
    own->ids = ToriMem_Calloc(ToriMem_Assets(), (size_t)cap, sizeof(*own->ids));
    assert(own->ids);
    return own;
}

static int
container_of(
    struct RSCache_Dat2Disk* disk,
    int table,
    int archive_id,
    struct CfgStore_Container* out,
    struct RSCache_Dat2DiskArchive** keep)
{
    struct RSCache_Dat2DiskArchive* a = RSCache_Dat2DiskArchiveNewLoadRaw(disk, table, archive_id);
    size_t container = 0;
    if( !a )
        return 0;
    a->archive_id = archive_id;
    a->table_id = table;
    if( !RSCache_Dat2DiskArchiveInitMetadata(disk, a) ||
        !RSCache_ArchiveRawContainerLength((const uint8_t*)a->data, (size_t)a->data_size, &container) )
    {
        RSCache_Dat2DiskArchiveFree(a);
        return 0;
    }
    out->table = table;
    out->archive = archive_id;
    out->bytes = (const uint8_t*)a->data;
    out->size = (int)container;
    out->file_count = a->file_count;
    out->file_ids = a->file_ids;
    *keep = a;
    return 1;
}

void
CfgStore_ContainersRead(
    struct CfgStore_Containers* out,
    struct RSCache_Dat2Disk* disk)
{
    struct RSCache_ReferenceTable* configs;
    struct RSCache_ReferenceTable* index;
    struct containers_owned* own;
    int cap;
    assert(out);
    assert(disk);
    memset(out, 0, sizeof(*out));
    configs = RSCache_Dat2DiskReferenceTable(disk, CFGSTORE_TABLE_CONFIGS);
    assert(configs && "cfgstore: the cache has no config table");
    index = RSCache_Dat2DiskReferenceTable(disk, CFGSTORE_TABLE_DBINDEX);
    cap = CONFIG_KINDS + (index ? index->archive_count : 0);
    own = containers_owned_new(cap);
    out->items = ToriMem_Calloc(ToriMem_Assets(), (size_t)cap, sizeof(*out->items));
    assert(out->items);
    for( int k = 0; k < CONFIG_KINDS; k++ )
    {
        /* A group this cache's era predates is no container at all, as the
         * boot gather has it (task_dat2_cfgstore_gather.c): the store builds
         * with that kind empty. Any other missing group is a broken cache. */
        if( !RSCache_ReferenceTableHasArchive(configs, k_config_kinds[k]) &&
            CfgStore_ConfigGroupMayBeAbsent(k_config_kinds[k]) )
            continue;
        int ok = container_of(disk, CFGSTORE_TABLE_CONFIGS, k_config_kinds[k], &out->items[out->count],
            &own->archives[out->count]);
        assert(ok && "cfgstore: a config group the store needs is not in the cache");
        (void)ok;
        out->count++;
    }
    for( int t = 0; index && t < index->archive_count; t++ )
    {
        if( !RSCache_ReferenceTableHasArchive(index, t) )
            continue;
        if( container_of(disk, CFGSTORE_TABLE_DBINDEX, t, &out->items[out->count], &own->archives[out->count]) )
            out->count++;
    }
    own->count = out->count;
    out->owned = own;
}

void
CfgStore_ContainersInit(
    struct CfgStore_Containers* out,
    int cap)
{
    assert(out);
    assert(cap > 0);
    memset(out, 0, sizeof(*out));
    out->owned = containers_owned_new(cap);
    out->items = ToriMem_Calloc(ToriMem_Assets(), (size_t)cap, sizeof(*out->items));
    assert(out->items);
}

void
CfgStore_ContainersAdd(
    struct CfgStore_Containers* c,
    int table,
    int archive,
    const uint8_t* bytes,
    int size,
    int file_count,
    const int* file_ids)
{
    struct containers_owned* own;
    struct CfgStore_Container* item;
    size_t container = 0;
    bool ok;

    assert(c);
    assert(c->owned);
    assert(bytes);
    assert(size > 0);
    assert(file_count > 0);
    assert(file_ids);
    own = (struct containers_owned*)c->owned;
    assert(c->count < own->cap);
    ok = RSCache_ArchiveRawContainerLength(bytes, (size_t)size, &container);
    assert(ok && "cfgstore: a gathered container is malformed");
    (void)ok;
    own->bytes[c->count] = ToriMem_Alloc(ToriMem_Assets(), container);
    assert(own->bytes[c->count]);
    memcpy(own->bytes[c->count], bytes, container);
    own->ids[c->count] = ToriMem_Alloc(ToriMem_Assets(), (size_t)file_count * sizeof(int));
    assert(own->ids[c->count]);
    memcpy(own->ids[c->count], file_ids, (size_t)file_count * sizeof(int));
    item = &c->items[c->count];
    item->table = table;
    item->archive = archive;
    item->size = (int)container;
    item->bytes = own->bytes[c->count];
    item->file_count = file_count;
    item->file_ids = own->ids[c->count];
    c->count++;
    own->count = c->count;
}

uint64_t
CfgStore_ContainersBytes(const struct CfgStore_Containers* c)
{
    uint64_t n = 0;
    assert(c);
    for( int i = 0; i < c->count; i++ )
        n += (uint64_t)c->items[i].size;
    return n;
}

void
CfgStore_ContainersFree(struct CfgStore_Containers* c)
{
    struct containers_owned* own;
    if( !c || !c->owned )
        return;
    own = (struct containers_owned*)c->owned;
    for( int i = 0; i < own->count; i++ )
    {
        if( own->archives[i] )
            RSCache_Dat2DiskArchiveFree(own->archives[i]);
        ToriMem_Free(ToriMem_Assets(), own->bytes[i]);
        ToriMem_Free(ToriMem_Assets(), own->ids[i]);
    }
    ToriMem_Free(ToriMem_Assets(), own->archives);
    ToriMem_Free(ToriMem_Assets(), own->bytes);
    ToriMem_Free(ToriMem_Assets(), own->ids);
    ToriMem_Free(ToriMem_Assets(), own);
    ToriMem_Free(ToriMem_Assets(), c->items);
    memset(c, 0, sizeof(*c));
}

/* ----------------------------------------------------------------- input --- */

/* The decompressed groups and where their members end. The members are read
 * in place in `raw`: no copy of a group is made. */
struct input_owned
{
    char** raw;       /* decompressed group bytes (RSCACHE_MALLOC) */
    int* raw_size;
    struct RSCache_FileListPacked* lists;
    struct CfgStore_Group* dbindex;
    int* dbindex_tables;
    int count;
    int ndb;
};

static struct input_owned*
input_owned_new(
    struct CfgStore_DiskInput* out,
    const struct CfgStore_Containers* containers,
    const struct RSCache* profile)
{
    struct input_owned* own;
    int const n = containers->count;

    memset(out, 0, sizeof(*out));
    out->input.profile = profile;
    own = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*own));
    assert(own);
    assert(n > 0);
    own->count = n;
    own->raw = ToriMem_Calloc(ToriMem_Assets(), (size_t)n, sizeof(*own->raw));
    own->raw_size = ToriMem_Calloc(ToriMem_Assets(), (size_t)n, sizeof(*own->raw_size));
    own->lists = ToriMem_Calloc(ToriMem_Assets(), (size_t)n, sizeof(*own->lists));
    own->dbindex = ToriMem_Calloc(ToriMem_Assets(), (size_t)n, sizeof(*own->dbindex));
    own->dbindex_tables = ToriMem_Calloc(ToriMem_Assets(), (size_t)n, sizeof(*own->dbindex_tables));
    assert(own->raw);
    assert(own->raw_size);
    assert(own->lists);
    assert(own->dbindex);
    assert(own->dbindex_tables);
    out->owned = own;
    return own;
}

/* Container i's group, decompressed and split, joins the input. */
static void
input_attach(
    struct CfgStore_DiskInput* out,
    const struct CfgStore_Container* c,
    int i)
{
    struct input_owned* own = (struct input_owned*)out->owned;
    struct CfgStore_Group* g = NULL;

    assert(own->lists[i].ends);
    out->bytes_compressed += (uint64_t)c->size;
    out->bytes_raw += (uint64_t)own->raw_size[i];
    if( c->table == CFGSTORE_TABLE_CONFIGS )
    {
        struct CfgStore_Group* config_groups[CONFIG_KINDS] = {
            &out->input.obj,   &out->input.npc,    &out->input.loc,        &out->input.enums, &out->input.structs,
            &out->input.params, &out->input.inv,   &out->input.mapelement, &out->input.dbrow, &out->input.dbtable,
        };
        for( int k = 0; k < CONFIG_KINDS; k++ )
            if( k_config_kinds[k] == c->archive )
                g = config_groups[k];
        assert(g);
    }
    else
    {
        assert(c->table == CFGSTORE_TABLE_DBINDEX);
        own->dbindex_tables[own->ndb] = c->archive;
        g = &own->dbindex[own->ndb++];
        out->input.dbindex_count = own->ndb;
        out->input.dbindex_tables = own->dbindex_tables;
        out->input.dbindex = own->dbindex;
    }
    g->count = c->file_count;
    g->ids = c->file_ids;
    g->data = own->lists[i].data;
    g->ends = own->lists[i].ends;
}

/* Container i decompressed whole (any compression), into own->raw[i]. */
static void
input_decompress_whole(
    struct input_owned* own,
    const struct CfgStore_Container* c,
    int i)
{
    struct RSCache_Dat2DiskArchive a;
    bool ok;

    memset(&a, 0, sizeof(a));
    a.data = RSCACHE_MALLOC((size_t)c->size);
    assert(a.data);
    memcpy(a.data, c->bytes, (size_t)c->size);
    a.data_size = c->size;
    a.table_id = c->table;
    a.archive_id = c->archive;
    ok = RSCache_ArchiveDecryptDecompress(&a, NULL);
    assert(ok && "cfgstore: a container did not decompress");
    (void)ok;
    own->raw[i] = a.data;
    own->raw_size[i] = a.data_size;
}

void
CfgStore_DiskInputFromContainers(
    struct CfgStore_DiskInput* out,
    const struct CfgStore_Containers* containers,
    const struct RSCache* profile)
{
    struct input_owned* own;
    assert(out);
    assert(containers);
    assert(profile);
    own = input_owned_new(out, containers, profile);
    for( int i = 0; i < containers->count; i++ )
    {
        const struct CfgStore_Container* c = &containers->items[i];
        input_decompress_whole(own, c, i);
        {
            int const rc = RSCache_FileListPackedDecode(own->raw[i], own->raw_size[i], c->file_count, &own->lists[i]);
            assert(rc == 0 && "cfgstore: a config group is malformed");
            (void)rc;
        }
        input_attach(out, c, i);
    }
}

/* The groups' bytes and ends: everything the builder's Steps read and its
 * Finish does not (it reads only ids and counts, which are the containers'). */
static void
input_release_groups(struct input_owned* own)
{
    for( int i = 0; i < own->count; i++ )
    {
        RSCache_FileListPackedFree(&own->lists[i]);
        if( own->raw[i] )
            RSCACHE_FREE(own->raw[i]);
        own->raw[i] = NULL;
    }
}

void
CfgStore_DiskInputFree(struct CfgStore_DiskInput* in)
{
    struct input_owned* own;
    if( !in || !in->owned )
        return;
    own = (struct input_owned*)in->owned;
    input_release_groups(own);
    ToriMem_Free(ToriMem_Assets(), own->raw);
    ToriMem_Free(ToriMem_Assets(), own->raw_size);
    ToriMem_Free(ToriMem_Assets(), own->lists);
    ToriMem_Free(ToriMem_Assets(), own->dbindex);
    ToriMem_Free(ToriMem_Assets(), own->dbindex_tables);
    ToriMem_Free(ToriMem_Assets(), own);
    memset(in, 0, sizeof(*in));
}

/* ---------------------------------------------------------------- staged --- */

enum
{
    STAGED_DECOMPRESS = 0, /* container `at`, a piece at a time */
    STAGED_SPLIT,          /* container `at`'s split, a piece at a time */
    STAGED_BUILD,          /* the builder */
    STAGED_READY,
};

struct CfgStore_Staged
{
    const struct CfgStore_Containers* containers;
    struct CfgStore_DiskInput in;
    int phase;
    int at;
    /* container `at`, when it is a bzip2 one being streamed */
    struct bzip_stream* stream;
    int written;
    struct RSCache_FileListSplit split;
    struct CfgStore_Builder* builder;
};

static uint32_t
staged_be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

struct CfgStore_Staged*
CfgStore_StagedNew(
    const struct CfgStore_Containers* containers,
    const struct RSCache* profile)
{
    struct CfgStore_Staged* s;

    assert(containers);
    assert(profile);
    assert(containers->count > 0);
    s = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*s));
    assert(s);
    s->containers = containers;
    (void)input_owned_new(&s->in, containers, profile);
    s->phase = STAGED_DECOMPRESS;
    return s;
}

/* Begin container `at`'s decompress: a bzip2 container (every config group
 * the store reads) is streamed; anything else is small and done whole. */
static void
staged_decompress_begin(struct CfgStore_Staged* s)
{
    struct input_owned* own = (struct input_owned*)s->in.owned;
    const struct CfgStore_Container* c = &s->containers->items[s->at];

    if( c->size >= 9 && c->bytes[0] == 1 )
    {
        uint32_t const clen = staged_be32(c->bytes + 1);
        uint32_t const ulen = staged_be32(c->bytes + 5);
        assert(9u + clen <= (uint32_t)c->size);
        own->raw[s->at] = RSCACHE_MALLOC(ulen ? (size_t)ulen : 1u);
        assert(own->raw[s->at]);
        own->raw_size[s->at] = (int)ulen;
        s->stream = bzip_stream_open((const int8_t*)(c->bytes + 9), (int)clen);
        assert(s->stream && "cfgstore: a bzip2 container did not open");
        s->written = 0;
        return;
    }
    input_decompress_whole(own, c, s->at);
}

/* A piece of container `at`'s decompress. 1 when it is whole. */
static int
staged_decompress_step(struct CfgStore_Staged* s)
{
    struct input_owned* own = (struct input_owned*)s->in.owned;
    int room;
    int n;

    if( !s->stream )
        return 1;
    room = own->raw_size[s->at] - s->written;
    if( room > CFGSTORE_STAGED_RAW_BYTES )
        room = CFGSTORE_STAGED_RAW_BYTES;
    if( room > 0 )
    {
        n = bzip_stream_read(s->stream, (int8_t*)own->raw[s->at] + s->written, room);
        assert(n >= 0 && "cfgstore: a bzip2 container is corrupt");
        s->written += n;
        if( n > 0 && s->written < own->raw_size[s->at] )
            return 0;
    }
    /* Full, or the stream ended: it must have ended exactly at the stated size. */
    {
        int8_t probe;
        n = bzip_stream_read(s->stream, &probe, 1);
        assert(n == 0 && "cfgstore: a bzip2 container is longer than it says");
        assert(s->written == own->raw_size[s->at] && "cfgstore: a bzip2 container is shorter than it says");
    }
    bzip_stream_close(s->stream);
    s->stream = NULL;
    return 1;
}

int
CfgStore_StagedStep(struct CfgStore_Staged* s)
{
    struct input_owned* own;

    assert(s);
    own = (struct input_owned*)s->in.owned;
    if( s->phase == STAGED_DECOMPRESS )
    {
        if( !s->stream && !own->raw[s->at] )
            staged_decompress_begin(s);
        if( !staged_decompress_step(s) )
            return 0;
        {
            int const rc = RSCache_FileListSplitBegin(
                &s->split, own->raw[s->at], own->raw_size[s->at], s->containers->items[s->at].file_count);
            assert(rc == 0 && "cfgstore: a config group is malformed");
            (void)rc;
        }
        s->phase = STAGED_SPLIT;
        return 0;
    }
    if( s->phase == STAGED_SPLIT )
    {
        int const rc = RSCache_FileListSplitStep(&s->split, CFGSTORE_STAGED_SPLIT_ENTRIES);
        assert(rc >= 0 && "cfgstore: a config group is malformed");
        if( rc == 0 )
            return 0;
        RSCache_FileListSplitTake(&s->split, &own->lists[s->at]);
        input_attach(&s->in, &s->containers->items[s->at], s->at);
        s->at++;
        s->phase = s->at < s->containers->count ? STAGED_DECOMPRESS : STAGED_BUILD;
        return 0;
    }
    if( s->phase == STAGED_BUILD )
    {
        if( !s->builder )
            s->builder = CfgStore_BuilderNew(&s->in.input);
        if( !CfgStore_BuilderStep(s->builder, CFGSTORE_STAGED_RECORDS) )
            return 0;
        /* Every record is decoded: the 10 MB of decompressed groups go now,
         * before Finish lays out the store's block beside the staging. */
        input_release_groups(own);
        s->phase = STAGED_READY;
        return 1;
    }
    return 1;
}

void
CfgStore_StagedBytes(
    const struct CfgStore_Staged* s,
    uint64_t* out_compressed,
    uint64_t* out_raw)
{
    assert(s);
    assert(out_compressed);
    assert(out_raw);
    *out_compressed = s->in.bytes_compressed;
    *out_raw = s->in.bytes_raw;
}

struct CfgStore*
CfgStore_StagedFinish(
    struct CfgStore_Staged* s,
    struct CfgStore_BuildStats* stats)
{
    struct CfgStore* store;

    assert(s);
    assert(s->phase == STAGED_READY);
    store = CfgStore_BuilderFinish(s->builder, stats);
    s->builder = NULL;
    CfgStore_StagedFree(s);
    return store;
}

void
CfgStore_StagedFree(struct CfgStore_Staged* s)
{
    if( !s )
        return;
    if( s->stream )
        bzip_stream_close(s->stream);
    if( s->phase == STAGED_SPLIT )
        RSCache_FileListSplitAbandon(&s->split);
    assert(!s->builder && "cfgstore: a staged build given up mid-build");
    CfgStore_DiskInputFree(&s->in);
    ToriMem_Free(ToriMem_Assets(), s);
}
