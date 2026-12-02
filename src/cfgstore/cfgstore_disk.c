#include "cfgstore/cfgstore_disk.h"

#include "mem/torirs_mem.h"

#include <rscache.h>
#include "archive.h"
#include "dat2disk.h"
#include "datatypes/dat2_configs.h"
#include "filelist.h"
#include "reference_table.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* The config groups the store holds, in CfgStore_Input's order. */
static const int k_config_kinds[] = {
    RSCACHE_DAT2_CONFIG_KIND_OBJECT, RSCACHE_DAT2_CONFIG_KIND_NPC,    RSCACHE_DAT2_CONFIG_KIND_LOCS,
    RSCACHE_DAT2_CONFIG_KIND_ENUM,   RSCACHE_DAT2_CONFIG_KIND_STRUCT, RSCACHE_DAT2_CONFIG_KIND_PARAMS,
    RSCACHE_DAT2_CONFIG_KIND_INV,    RSCACHE_DAT2_CONFIG_KIND_AREA,   RSCACHE_DAT2_CONFIG_KIND_DBROW,
    RSCACHE_DAT2_CONFIG_KIND_DBTABLE,
};
#define CONFIG_KINDS ((int)(sizeof(k_config_kinds) / sizeof(k_config_kinds[0])))
#define TABLE_CONFIGS 2
#define TABLE_DBINDEX 21

struct containers_owned
{
    struct RSCache_Dat2DiskArchive** archives;
    int count;
};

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
    struct RSCache_ReferenceTable* index;
    struct containers_owned* own;
    int cap;
    assert(out);
    assert(disk);
    memset(out, 0, sizeof(*out));
    index = RSCache_Dat2DiskReferenceTable(disk, TABLE_DBINDEX);
    cap = CONFIG_KINDS + (index ? index->archive_count : 0);
    own = calloc(1, sizeof(*own));
    assert(own);
    own->archives = calloc((size_t)cap, sizeof(*own->archives));
    assert(own->archives);
    out->items = calloc((size_t)cap, sizeof(*out->items));
    assert(out->items);
    for( int k = 0; k < CONFIG_KINDS; k++ )
    {
        int ok = container_of(disk, TABLE_CONFIGS, k_config_kinds[k], &out->items[out->count],
            &own->archives[out->count]);
        assert(ok && "cfgstore: a config group the store needs is not in the cache");
        (void)ok;
        out->count++;
    }
    for( int t = 0; index && t < index->archive_count; t++ )
    {
        if( !RSCache_ReferenceTableHasArchive(index, t) )
            continue;
        if( container_of(disk, TABLE_DBINDEX, t, &out->items[out->count], &own->archives[out->count]) )
            out->count++;
    }
    own->count = out->count;
    out->owned = own;
}

void
CfgStore_ContainersFree(struct CfgStore_Containers* c)
{
    struct containers_owned* own;
    if( !c || !c->owned )
        return;
    own = (struct containers_owned*)c->owned;
    for( int i = 0; i < own->count; i++ )
        RSCache_Dat2DiskArchiveFree(own->archives[i]);
    free(own->archives);
    free(own);
    free(c->items);
    memset(c, 0, sizeof(*c));
}

struct input_owned
{
    struct RSCache_Dat2DiskArchive* archives;
    struct RSCache_FileList** lists;
    struct CfgStore_Group* dbindex;
    int* dbindex_tables;
    int count;
};

void
CfgStore_DiskInputFromContainers(
    struct CfgStore_DiskInput* out,
    const struct CfgStore_Containers* containers,
    const struct RSCache* profile)
{
    struct input_owned* own;
    struct CfgStore_Group* config_groups[CONFIG_KINDS];
    int ndb = 0;
    assert(out);
    assert(containers);
    assert(profile);
    memset(out, 0, sizeof(*out));
    out->input.profile = profile;
    config_groups[0] = &out->input.obj;
    config_groups[1] = &out->input.npc;
    config_groups[2] = &out->input.loc;
    config_groups[3] = &out->input.enums;
    config_groups[4] = &out->input.structs;
    config_groups[5] = &out->input.params;
    config_groups[6] = &out->input.inv;
    config_groups[7] = &out->input.mapelement;
    config_groups[8] = &out->input.dbrow;
    config_groups[9] = &out->input.dbtable;

    own = calloc(1, sizeof(*own));
    assert(own);
    own->count = containers->count;
    own->archives = calloc((size_t)containers->count, sizeof(*own->archives));
    own->lists = calloc((size_t)containers->count, sizeof(*own->lists));
    own->dbindex = calloc((size_t)containers->count, sizeof(*own->dbindex));
    own->dbindex_tables = calloc((size_t)containers->count, sizeof(*own->dbindex_tables));
    assert(own->archives);
    assert(own->lists);
    assert(own->dbindex);
    assert(own->dbindex_tables);

    for( int i = 0; i < containers->count; i++ )
    {
        const struct CfgStore_Container* c = &containers->items[i];
        struct RSCache_Dat2DiskArchive* a = &own->archives[i];
        struct CfgStore_Group* g = NULL;
        bool ok;
        a->data = RSCACHE_MALLOC((size_t)c->size);
        assert(a->data);
        memcpy(a->data, c->bytes, (size_t)c->size);
        a->data_size = c->size;
        a->table_id = c->table;
        a->archive_id = c->archive;
        out->bytes_compressed += (uint64_t)c->size;
        ok = RSCache_ArchiveDecryptDecompress(a, NULL);
        assert(ok && "cfgstore: a container did not decompress");
        (void)ok;
        out->bytes_raw += (uint64_t)a->data_size;
        own->lists[i] = RSCache_FileListNewFromDecode(a->data, a->data_size, c->file_count);
        assert(own->lists[i]);
        if( c->table == TABLE_CONFIGS )
        {
            for( int k = 0; k < CONFIG_KINDS; k++ )
                if( k_config_kinds[k] == c->archive )
                    g = config_groups[k];
            assert(g);
        }
        else
        {
            own->dbindex_tables[ndb] = c->archive;
            g = &own->dbindex[ndb++];
        }
        g->count = c->file_count;
        g->ids = c->file_ids;
        g->data = own->lists[i]->files;
        g->sizes = own->lists[i]->file_sizes;
    }
    out->input.dbindex_count = ndb;
    out->input.dbindex_tables = own->dbindex_tables;
    out->input.dbindex = own->dbindex;
    out->owned = own;
}

void
CfgStore_DiskInputFree(struct CfgStore_DiskInput* in)
{
    struct input_owned* own;
    if( !in || !in->owned )
        return;
    own = (struct input_owned*)in->owned;
    for( int i = 0; i < own->count; i++ )
    {
        if( own->lists[i] )
            RSCache_FileListFree(own->lists[i]);
        RSCACHE_FREE(own->archives[i].data);
    }
    free(own->archives);
    free(own->lists);
    free(own->dbindex);
    free(own->dbindex_tables);
    free(own);
    memset(in, 0, sizeof(*in));
}
