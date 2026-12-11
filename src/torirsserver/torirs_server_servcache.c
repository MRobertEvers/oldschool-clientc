/*
 * The server cache: see torirs_server_servcache.h.
 */
#include "torirs_server_servcache.h"

#include "dat2disk.h"
#include "reference_table.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char*
ToriRSServer_ServCacheEnv(void)
{
    const char* env = getenv(TORIRSSERVER_SERVCACHE_ENV);

    return env && env[0] ? env : NULL;
}

static uint32_t
get32(const uint8_t* in)
{
    return (uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3];
}

/* A named group of the server-only index, loaded whole. 1, or 0 after a
 * report naming it. */
static int
named_group_load(
    struct RSCache_Dat2Disk* disk,
    const char* dir,
    const char* name,
    struct TorirsPack_GroupFiles* out)
{
    int index = 0;
    int group = 0;

    memset(out, 0, sizeof(*out));
    if( !TorirsPack_FindNamedGroup(disk, name, &index, &group) )
    {
        fprintf(stderr,
                "torirsserver: server cache %s has no `%s` group -- it was not written by "
                "`torirspack build`, or by one older than this server\n",
                dir, name);
        return 0;
    }
    if( !TorirsPack_GroupFilesLoad(disk, index, group, out) )
    {
        fprintf(stderr, "torirsserver: server cache %s: the `%s` group (index %d group %d) does "
                        "not load\n",
                dir, name, index, group);
        return 0;
    }
    return 1;
}

int
ToriRSServer_ServCacheOpen(
    struct ToriRSServerCache* cache,
    const char* dir)
{
    char err[1600];

    assert(cache);
    assert(dir);
    memset(cache, 0, sizeof(*cache));
    snprintf(cache->dir, sizeof(cache->dir), "%s", dir);
    cache->disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    if( !cache->disk )
    {
        fprintf(stderr, "torirsserver: %s=%s is not a dat2 cache\n", TORIRSSERVER_SERVCACHE_ENV,
                dir);
        return 0;
    }
    if( !TorirsPack_StampLoadServer(dir, &cache->stamp, err, sizeof(err)) )
    {
        fprintf(stderr, "torirsserver: server cache: %s\n", err);
        ToriRSServer_ServCacheClose(cache);
        return 0;
    }
    if( !named_group_load(cache->disk, dir, TORIRSPACK_GROUP_FIELDS, &cache->fields) ||
        !named_group_load(cache->disk, dir, TORIRSPACK_GROUP_CLIENT_IDS, &cache->client_ids) ||
        !named_group_load(cache->disk, dir, TORIRSPACK_GROUP_INPUTS, &cache->inputs) )
    {
        ToriRSServer_ServCacheClose(cache);
        return 0;
    }
    {
        struct TorirsPack_GroupFiles lanes;
        char why[256];
        int index = 0;
        int group = 0;
        int ok;

        if( !named_group_load(cache->disk, dir, TORIRSPACK_GROUP_LANES, &lanes) )
        {
            ToriRSServer_ServCacheClose(cache);
            return 0;
        }
        ok = lanes.count == 1 && lanes.ids[0] == 0;
        if( !ok )
            snprintf(why, sizeof(why), "%d file(s), not the one file 0", lanes.count);
        ok = ok && TorirsPack_LanesDecode(lanes.data[0], lanes.sizes[0], &cache->lanes, why,
                                          sizeof(why));
        TorirsPack_GroupFilesFree(&lanes);
        if( !ok )
        {
            fprintf(stderr, "torirsserver: server cache %s: the `%s` group does not read: %s\n",
                    dir, TORIRSPACK_GROUP_LANES, why);
            ToriRSServer_ServCacheClose(cache);
            return 0;
        }
        cache->has_scripts =
            TorirsPack_FindNamedGroup(cache->disk, TORIRSPACK_GROUP_SCRIPTS, &index, &group);
    }
    if( !RSCache_Dat2DiskReferenceTable(cache->disk, TORIRSSERVER_SERVCACHE_CONFIG_INDEX) )
    {
        fprintf(stderr, "torirsserver: server cache %s has no config index (%d)\n", dir,
                TORIRSSERVER_SERVCACHE_CONFIG_INDEX);
        ToriRSServer_ServCacheClose(cache);
        return 0;
    }
    return 1;
}

void
ToriRSServer_ServCacheClose(struct ToriRSServerCache* cache)
{
    if( !cache )
        return;
    for( int kind = 0; kind < TORIRSSERVER_SERVCACHE_KINDS; kind++ )
        TorirsPack_GroupFilesFree(&cache->kinds[kind]);
    TorirsPack_GroupFilesFree(&cache->fields);
    TorirsPack_GroupFilesFree(&cache->client_ids);
    TorirsPack_GroupFilesFree(&cache->inputs);
    if( cache->disk )
        RSCache_Dat2DiskFree(cache->disk);
    memset(cache, 0, sizeof(*cache));
}

int
ToriRSServer_ServCacheKind(
    struct ToriRSServerCache* cache,
    int kind,
    const struct TorirsPack_GroupFiles** out)
{
    struct RSCache_ReferenceTable* table;
    struct TorirsPack_GroupFiles* files;

    assert(cache);
    assert(cache->disk);
    assert(out);
    assert(kind >= 0);
    assert(kind < TORIRSSERVER_SERVCACHE_KINDS);
    files = &cache->kinds[kind];
    *out = files;
    if( cache->kind_state[kind] )
        return 1;
    table = RSCache_Dat2DiskReferenceTable(cache->disk, TORIRSSERVER_SERVCACHE_CONFIG_INDEX);
    assert(table); /* ToriRSServer_ServCacheOpen refused a cache without one */
    if( kind >= table->archive_count || !RSCache_ReferenceTableHasArchive(table, kind) )
    {
        cache->kind_state[kind] = 2;
        return 1;
    }
    if( !TorirsPack_GroupFilesLoad(cache->disk, TORIRSSERVER_SERVCACHE_CONFIG_INDEX, kind,
                                   files) )
    {
        fprintf(stderr, "torirsserver: server cache %s: config group %d does not load\n",
                cache->dir, kind);
        return 0;
    }
    /* Every record splits by its trailer, checked once here so the walks
     * over it need not handle a record they cannot read. */
    for( int f = 0; f < files->count; f++ )
    {
        uint32_t client = 0;
        uint32_t section = 0;

        if( !TorirsPack_RecordSplit(files->data[f], files->sizes[f], &client, &section) )
        {
            fprintf(stderr,
                    "torirsserver: server cache %s: config %d record %u (%u bytes) does not "
                    "split by its trailer -- a truncated or foreign cache\n",
                    cache->dir, kind, files->ids[f], files->sizes[f]);
            TorirsPack_GroupFilesFree(files);
            return 0;
        }
    }
    cache->kind_state[kind] = 1;
    return 1;
}

int
ToriRSServer_ServCacheFields(
    const struct ToriRSServerCache* cache,
    int kind,
    const char** out_text,
    size_t* out_size)
{
    int at;

    assert(cache);
    assert(out_text);
    assert(out_size);
    at = TorirsPack_GroupFilesFind(&cache->fields, (uint32_t)kind);
    if( at < 0 )
    {
        *out_text = NULL;
        *out_size = 0;
        return 0;
    }
    *out_text = (const char*)cache->fields.data[at];
    *out_size = cache->fields.sizes[at];
    return 1;
}

int
ToriRSServer_ServCacheClientIdBound(
    const struct ToriRSServerCache* cache,
    int kind)
{
    int at;
    int count;
    uint32_t last;

    assert(cache);
    at = TorirsPack_GroupFilesFind(&cache->client_ids, (uint32_t)kind);
    if( at < 0 )
    {
        fprintf(stderr, "torirsserver: server cache %s: `%s` has no set for config %d\n",
                cache->dir, TORIRSPACK_GROUP_CLIENT_IDS, kind);
        return -1;
    }
    count = TorirsPack_IdsDecode(cache->client_ids.data[at], cache->client_ids.sizes[at], NULL,
                                 0);
    if( count < 0 )
    {
        fprintf(stderr, "torirsserver: server cache %s: `%s` config %d is not an id list\n",
                cache->dir, TORIRSPACK_GROUP_CLIENT_IDS, kind);
        return -1;
    }
    if( count == 0 )
        return 0;
    /* Ascending (TorirsPack_IdsDecode refuses any other order): the last is
     * the highest. */
    last = get32(cache->client_ids.data[at] + 4 + 4 * (uint32_t)(count - 1));
    return (int)(last + 1);
}

int
ToriRSServer_ServCacheNames(
    struct ToriRSServerCache* cache,
    const char* table,
    ToriRSServerServCacheNameFn visit,
    void* context)
{
    struct TorirsPack_GroupFiles files;
    char name[512];
    int count;

    assert(cache);
    assert(cache->disk);
    assert(table);
    assert(visit);
    if( !named_group_load(cache->disk, cache->dir, table, &files) )
        return -1;
    for( int f = 0; f < files.count; f++ )
    {
        if( files.sizes[f] == 0 || files.sizes[f] >= sizeof(name) ||
            memchr(files.data[f], 0, files.sizes[f]) )
        {
            fprintf(stderr, "torirsserver: server cache %s: `%s` %u is not a name\n", cache->dir,
                    table, files.ids[f]);
            TorirsPack_GroupFilesFree(&files);
            return -1;
        }
        memcpy(name, files.data[f], files.sizes[f]);
        name[files.sizes[f]] = '\0';
        visit(context, (int)files.ids[f], name);
    }
    count = files.count;
    TorirsPack_GroupFilesFree(&files);
    return count;
}

/* The tag as hex, for a refusal. */
static void
tag_text(
    const struct RSCache_PackStamp* stamp,
    char* out,
    size_t cap)
{
    size_t at = 0;

    out[0] = '\0';
    for( uint32_t i = 0; i < stamp->tag_length && at + 3 < cap; i++ )
        at += (size_t)snprintf(out + at, cap - at, "%02x", stamp->tag[i]);
    if( stamp->tag_length == 0 )
        snprintf(out, cap, "%s", "(empty)");
}

int
ToriRSServer_ServCacheStampCheck(
    const struct ToriRSServerCache* cache,
    const char* client_dir)
{
    char resolved[1100];
    char err[1600];
    char ours_tag[2 * RSCACHE_PACKSTAMP_TAG_MAX + 8];
    char theirs_tag[2 * RSCACHE_PACKSTAMP_TAG_MAX + 8];
    struct RSCache_PackStamp client;
    struct RSCache_Dat2Disk* probe;
    uint32_t actual = 0;
    int ok = 1;

    assert(cache);
    assert(client_dir);
    /* The directory the world opens (ToriRSServer_CacheOpen): the one ../
     * fallback, so a server run from src/ checks the cache it serves. */
    snprintf(resolved, sizeof(resolved), "%s", client_dir);
    probe = RSCache_Dat2DiskNewReadOnlyFromDirectory(resolved);
    if( !probe )
    {
        snprintf(resolved, sizeof(resolved), "../%s", client_dir);
        probe = RSCache_Dat2DiskNewReadOnlyFromDirectory(resolved);
        if( !probe )
            snprintf(resolved, sizeof(resolved), "%s", client_dir);
    }
    if( probe )
        RSCache_Dat2DiskFree(probe);
    tag_text(&cache->stamp, ours_tag, sizeof(ours_tag));
    if( !TorirsPack_StampLoadClient(resolved, &client, &actual, err, sizeof(err)) )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the client cache this server serves "
                "(TORIRSSERVER_CACHE=%s) cannot be checked against the server cache %s: %s.\n"
                "torirsserver:   the server cache's stamp: layout_hash=%016llx master_crc=%08x "
                "tag=%s\n"
                "torirsserver:   serve the client cache the same `torirspack build` wrote "
                "(--client-out)\n",
                resolved, cache->dir, err, (unsigned long long)cache->stamp.layout_hash,
                cache->stamp.master_crc, ours_tag);
        return 0;
    }
    tag_text(&client, theirs_tag, sizeof(theirs_tag));
    if( !RSCache_PackStampMatch(&cache->stamp, &client) )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the client cache %s is not the one the server "
                "cache %s was built with:\n"
                "torirsserver:   layout_hash  server %016llx  client %016llx%s\n"
                "torirsserver:   master_crc   server %08x  client %08x%s\n"
                "torirsserver:   tag          server %s  client %s%s\n"
                "torirsserver:   build both with one `torirspack build` and serve its "
                "--client-out\n",
                resolved, cache->dir, (unsigned long long)cache->stamp.layout_hash,
                (unsigned long long)client.layout_hash,
                cache->stamp.layout_hash != client.layout_hash ? "  DIFFER" : "",
                cache->stamp.master_crc, client.master_crc,
                cache->stamp.master_crc != client.master_crc ? "  DIFFER" : "", ours_tag,
                theirs_tag,
                cache->stamp.tag_length != client.tag_length ||
                        memcmp(cache->stamp.tag, client.tag, cache->stamp.tag_length) != 0
                    ? "  DIFFER"
                    : "");
        ok = 0;
    }
    if( actual != cache->stamp.master_crc )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the client cache %s does not have the master "
                "index its stamp names: its reference tables make master_crc %08x, the server "
                "cache %s was built against %08x -- the cache was changed after the build, or "
                "the pack.stamp was copied onto another cache\n",
                resolved, actual, cache->dir, cache->stamp.master_crc);
        ok = 0;
    }
    if( ok )
        fprintf(stderr,
                "torirsserver: the client cache %s is the server cache's own (layout_hash "
                "%016llx, master_crc %08x, tag %s)\n",
                resolved, (unsigned long long)cache->stamp.layout_hash, actual, ours_tag);
    return ok;
}

int
ToriRSServer_ServCacheLanesCheck(const struct ToriRSServerCache* cache)
{
    char records[1200];
    char scripts[1200];

    assert(cache);
    TorirsPack_LaneListText(&cache->lanes.records, records, sizeof(records));
    if( cache->has_scripts != cache->lanes.has_scripts )
    {
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the server cache %s %s scripts, and its `%s` "
                "group %s which lanes they were compiled with -- a cache this build of "
                "`torirspack` did not write; rebuild it\n",
                cache->dir, cache->has_scripts ? "packs" : "packs no", TORIRSPACK_GROUP_LANES,
                cache->lanes.has_scripts ? "says" : "does not say");
        return 0;
    }
    if( cache->has_scripts &&
        !TorirsPack_LaneListSameSet(&cache->lanes.records, &cache->lanes.scripts) )
    {
        TorirsPack_LaneListText(&cache->lanes.scripts, scripts, sizeof(scripts));
        fprintf(stderr,
                "torirsserver: REFUSING TO BOOT: the server cache %s's records were composed "
                "with lane(s) %s and its scripts compiled with lane(s) %s: a script would run "
                "against records of another composition. Compile the scripts with the "
                "records' lanes and rebuild the cache\n",
                cache->dir, records, scripts);
        return 0;
    }
    fprintf(stderr, "torirsserver: the server cache %s was composed with lane(s) %s%s\n",
            cache->dir, records,
            cache->has_scripts ? " (records and scripts; the spawns are checked as they load)"
                               : " (records; it packs no scripts)");
    return 1;
}

void
ToriRSServer_ServCacheStampText(
    const char* dir,
    char* out,
    size_t cap)
{
    struct RSCache_PackStamp stamp;
    char err[1600];

    assert(dir);
    assert(out);
    if( !TorirsPack_StampLoadServer(dir, &stamp, err, sizeof(err)) )
    {
        snprintf(out, cap, "%s", "");
        return;
    }
    snprintf(out, cap, "%016llx:%08x", (unsigned long long)stamp.layout_hash, stamp.master_crc);
}
