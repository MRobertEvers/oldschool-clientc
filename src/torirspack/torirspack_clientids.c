/*
 * No server-only id in a client cache: torirspack_clientids.h.
 */
#include "torirspack_clientids.h"

#include "rscache_nameids.h"

#include <rscache.h>

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* The namespaces whose records a client cache's config groups hold. */
static const struct
{
    const char* ns;
    int config_kind;
} k_groups[] = {
    { "underlay",  RSCACHE_DAT2_CONFIG_KIND_UNDERLAY  },
    { "idk",       RSCACHE_DAT2_CONFIG_KIND_IDENTKIT  },
    { "overlay",   RSCACHE_DAT2_CONFIG_KIND_OVERLAY   },
    { "inv",       RSCACHE_DAT2_CONFIG_KIND_INV       },
    { "loc",       RSCACHE_DAT2_CONFIG_KIND_LOCS      },
    { "enum",      RSCACHE_DAT2_CONFIG_KIND_ENUM      },
    { "npc",       RSCACHE_DAT2_CONFIG_KIND_NPC       },
    { "obj",       RSCACHE_DAT2_CONFIG_KIND_OBJECT    },
    { "param",     RSCACHE_DAT2_CONFIG_KIND_PARAMS    },
    { "seq",       RSCACHE_DAT2_CONFIG_KIND_SEQUENCE  },
    { "spotanim",  RSCACHE_DAT2_CONFIG_KIND_SPOTANIM  },
    { "varbit",    RSCACHE_DAT2_CONFIG_KIND_VARBIT    },
    { "varp",      RSCACHE_DAT2_CONFIG_KIND_VARPLAYER },
    { "hitsplat",  RSCACHE_DAT2_CONFIG_KIND_HITSPLAT  },
    { "healthbar", RSCACHE_DAT2_CONFIG_KIND_HEALTHBAR },
    { "struct",    RSCACHE_DAT2_CONFIG_KIND_STRUCT    },
    { "dbrow",     RSCACHE_DAT2_CONFIG_KIND_DBROW     },
    { "dbtable",   RSCACHE_DAT2_CONFIG_KIND_DBTABLE   },
};

/* The record types whose bodies carry a param map (opcode 249). */
static int
kind_has_params(int config_kind)
{
    return config_kind == RSCACHE_DAT2_CONFIG_KIND_OBJECT ||
           config_kind == RSCACHE_DAT2_CONFIG_KIND_NPC ||
           config_kind == RSCACHE_DAT2_CONFIG_KIND_LOCS ||
           config_kind == RSCACHE_DAT2_CONFIG_KIND_STRUCT ||
           config_kind == RSCACHE_DAT2_CONFIG_KIND_INV;
}

static int
copy_keys(
    const struct RSCache_Params* params,
    int32_t* keys,
    int capacity)
{
    for( int i = 0; i < params->count && i < capacity; i++ )
        keys[i] = params->keys[i];
    return params->count;
}

int
TorirsPack_BodyParamKeys(
    const struct RSCache* profile,
    int config_kind,
    const uint8_t* data,
    int size,
    int32_t* keys,
    int capacity)
{
    char* copy;
    int count = -1;

    assert(profile);
    assert(data);
    assert(keys);
    if( !kind_has_params(config_kind) )
        return -1;
    /* The object decoders take a mutable buffer. */
    copy = malloc((size_t)size + 1);
    assert(copy);
    memcpy(copy, data, (size_t)size);
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_OBJECT )
    {
        struct RSCache_Dat2ConfigObj* obj = RSCache_Dat2ConfigObjNewDecodeProfile(profile, copy, size);
        if( obj )
        {
            count = copy_keys(&obj->params, keys, capacity);
            RSCache_Dat2ConfigObjFree(obj);
        }
    }
    else if( config_kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
    {
        struct RSCache_Dat2ConfigNpc* npc = RSCache_Dat2ConfigNpcNewDecodeProfile(profile, copy, size);
        if( npc )
        {
            count = copy_keys(&npc->params, keys, capacity);
            RSCache_Dat2ConfigNpcFree(npc);
        }
    }
    else if( config_kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
    {
        struct RSCache_Dat2ConfigLoc* loc = RSCache_Dat2ConfigLocNewDecodeProfile(profile, copy, size);
        if( loc )
        {
            count = copy_keys(&loc->params, keys, capacity);
            RSCache_Dat2ConfigLocFree(loc);
        }
    }
    else if( config_kind == RSCACHE_DAT2_CONFIG_KIND_STRUCT )
    {
        struct RSCache_Dat2ConfigStruct entry;
        memset(&entry, 0, sizeof(entry));
        RSCache_Dat2ConfigStructDecodeInplace(&entry, copy, size);
        count = copy_keys(&entry.params, keys, capacity);
        RSCache_Dat2ConfigStructFreeInplace(&entry);
    }
    else
    {
        struct RSCache_Dat2ConfigInv entry;
        memset(&entry, 0, sizeof(entry));
        RSCache_Dat2ConfigInvDecodeInplace(&entry, copy, size);
        count = copy_keys(&entry.params, keys, capacity);
        RSCache_Dat2ConfigInvFreeInplace(&entry);
    }
    free(copy);
    return count;
}

/* The first server-only id of `ns` in `content_root`'s tables, or -1 when the
 * tree says nothing about the namespace (no member index, no table). */
static int64_t
first_server_only(
    const char* content_root,
    const char* ns,
    struct RSCache_NameIds* ids,
    FILE* out)
{
    char err[1600];

    if( !RSCache_NameIdsLoad(content_root, ns, ids, err, (int)sizeof(err)) )
    {
        fprintf(out, "client-ids: %s\n", err);
        return -2;
    }
    if( ids->high_water < 0 && ids->count == 0 )
        return -1;
    return (int64_t)ids->server_base;
}

static const char*
name_at(
    const struct RSCache_NameIds* ids,
    int64_t id)
{
    for( int r = 0; r < ids->count; r++ )
    {
        if( (int64_t)ids->rows[r].id == id )
            return ids->rows[r].name;
    }
    return "?";
}

int
TorirsPack_ClientIdsCheck(
    const char* client_dir,
    const char* content_root,
    int revision,
    FILE* out)
{
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct RSCache_NameIds params;
    int64_t param_base;
    int table;
    int leaks = 0;
    int groups = 0;
    long bodies = 0;
    long keys_seen = 0;

    assert(client_dir);
    assert(content_root);
    assert(out);
    profile = RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, revision,
                                         RSCACHE_QUIRK_NONE);
    if( !profile.rev )
    {
        fprintf(out, "client-ids: rscache has no table for revision %d\n", revision);
        return -1;
    }
    disk = RSCache_Dat2DiskNewFromDirectory(client_dir);
    if( !disk )
    {
        fprintf(out, "client-ids: %s is not a dat2 cache\n", client_dir);
        return -1;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_CONFIGS);
    param_base = first_server_only(content_root, "param", &params, out);
    if( param_base == -2 )
    {
        RSCache_Dat2DiskFree(disk);
        return -1;
    }

    for( size_t g = 0; g < sizeof(k_groups) / sizeof(k_groups[0]); g++ )
    {
        struct RSCache_NameIds ids;
        struct RSCache_Dat2DiskArchive* archive;
        struct RSCache_FileList* files;
        int64_t base = first_server_only(content_root, k_groups[g].ns, &ids, out);
        int has_params = kind_has_params(k_groups[g].config_kind) && param_base >= 0;
        int group_leaks = 0;

        if( base == -2 )
        {
            RSCache_NameIdsFree(&params);
            RSCache_Dat2DiskFree(disk);
            return -1;
        }
        if( base < 0 && !has_params )
        {
            RSCache_NameIdsFree(&ids);
            continue;
        }
        archive = RSCache_Dat2DiskArchiveNewLoad(disk, table, k_groups[g].config_kind);
        if( !archive || !RSCache_Dat2DiskArchiveInitMetadata(disk, archive) )
        {
            /* A client cache with no group for the type holds none of it. */
            if( archive )
                RSCache_Dat2DiskArchiveFree(archive);
            RSCache_NameIdsFree(&ids);
            continue;
        }
        files = RSCache_FileListNewFromDecode(archive->data, archive->data_size,
                                              archive->file_count);
        assert(files);
        groups++;
        for( int i = 0; i < archive->file_count; i++ )
        {
            int64_t id = archive->file_ids ? archive->file_ids[i] : i;

            if( base >= 0 && id >= base )
            {
                if( group_leaks++ < 20 )
                    fprintf(out, "client-ids: %s: %s %lld (%s) is server-only and in the client "
                                 "cache\n",
                            client_dir, k_groups[g].ns, (long long)id, name_at(&ids, id));
                leaks++;
            }
            if( has_params && files->file_sizes[i] > 0 )
            {
                int32_t keys[512];
                int count = TorirsPack_BodyParamKeys(&profile, k_groups[g].config_kind,
                                                     (const uint8_t*)files->files[i],
                                                     files->file_sizes[i], keys, 512);

                bodies++;
                if( count < 0 )
                {
                    fprintf(out, "client-ids: %s: %s %lld does not decode\n", client_dir,
                            k_groups[g].ns, (long long)id);
                    leaks++;
                    continue;
                }
                assert(count <= 512);
                keys_seen += count;
                for( int k = 0; k < count; k++ )
                {
                    if( keys[k] < param_base )
                        continue;
                    if( group_leaks++ < 20 )
                        fprintf(out, "client-ids: %s: %s %lld carries server-only param %d (%s) "
                                     "in its body\n",
                                client_dir, k_groups[g].ns, (long long)id, keys[k],
                                name_at(&params, keys[k]));
                    leaks++;
                }
            }
        }
        if( group_leaks > 20 )
            fprintf(out, "client-ids: %s: %s: %d leak(s) in all\n", client_dir, k_groups[g].ns,
                    group_leaks);
        RSCache_FileListFree(files);
        RSCache_Dat2DiskArchiveFree(archive);
        RSCache_NameIdsFree(&ids);
    }
    RSCache_NameIdsFree(&params);
    RSCache_Dat2DiskFree(disk);
    fprintf(out, "client-ids: %s: %d config group(s), %ld body(ies) with %ld param key(s): %d "
                 "server-only id(s)\n",
            client_dir, groups, bodies, keys_seen, leaks);
    return leaks;
}
