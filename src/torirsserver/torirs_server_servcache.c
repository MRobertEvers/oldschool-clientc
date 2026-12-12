/*
 * The server cache: see torirs_server_servcache.h.
 */
#include "torirs_server_servcache.h"

#include "torirs_server.h"
#include "../cache/cache_wide_ids.h"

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
    ToriRSServer_ServCacheDropRecords(cache);
    TorirsPack_GroupFilesFree(&cache->fields);
    TorirsPack_GroupFilesFree(&cache->client_ids);
    TorirsPack_GroupFilesFree(&cache->inputs);
    if( cache->disk )
        RSCache_Dat2DiskFree(cache->disk);
    if( cache->client_disk )
        RSCache_Dat2DiskFree(cache->client_disk);
    memset(cache, 0, sizeof(*cache));
}

void
ToriRSServer_ServCacheDropRecords(struct ToriRSServerCache* cache)
{
    assert(cache);
    for( int kind = 0; kind < TORIRSSERVER_SERVCACHE_KINDS; kind++ )
        TorirsPack_GroupFilesFree(&cache->kinds[kind]);
    memset(cache->kind_state, 0, sizeof(cache->kind_state));
}

static struct ToriRSServerCache* g_running;
static ToriRSServerServCacheClientFn g_client_opener;

struct ToriRSServerCache*
ToriRSServer_ServCacheRunning(void)
{
    return g_running;
}

void
ToriRSServer_ServCacheSetRunning(struct ToriRSServerCache* cache)
{
    assert(cache);
    assert(cache->disk);
    assert(cache != g_running);
    ToriRSServer_ServCacheDropRecords(cache);
    ToriRSServer_ServCacheRunningFree();
    g_running = cache;
}

void
ToriRSServer_ServCacheRunningFree(void)
{
    if( !g_running )
        return;
    ToriRSServer_ServCacheClose(g_running);
    free(g_running);
    g_running = NULL;
}

void
ToriRSServer_ServCacheResolveClientDir(
    const char* dir,
    char* out,
    size_t cap)
{
    char probe[1200];
    FILE* f;

    assert(dir);
    assert(out);
    snprintf(probe, sizeof(probe), "%s/main_file_cache.idx255", dir);
    f = fopen(probe, "rb");
    if( !f )
    {
        snprintf(probe, sizeof(probe), "../%s/main_file_cache.idx255", dir);
        f = fopen(probe, "rb");
        if( f )
        {
            fclose(f);
            snprintf(out, cap, "../%s", dir);
            return;
        }
    }
    else
        fclose(f);
    snprintf(out, cap, "%s", dir);
}

int
ToriRSServer_ServCacheOpenClient(struct ToriRSServerCache* cache)
{
    assert(cache);
    assert(cache->client_dir[0]);
    assert(!cache->client_disk);
    cache->client_disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(cache->client_dir);
    if( !cache->client_disk )
    {
        fprintf(stderr, "torirsserver: the client cache %s does not open as a dat2 cache\n",
                cache->client_dir);
        return 0;
    }
    return 1;
}

struct RSCache_Dat2Disk*
ToriRSServer_ServCacheTakeClient(struct ToriRSServerCache* cache)
{
    struct RSCache_Dat2Disk* disk;

    assert(cache);
    disk = cache->client_disk;
    cache->client_disk = NULL;
    return disk;
}

void
ToriRSServer_ServCacheSetClientOpener(ToriRSServerServCacheClientFn opener)
{
    g_client_opener = opener;
}

ToriRSServerServCacheClientFn
ToriRSServer_ServCacheClientOpener(void)
{
    return g_client_opener;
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
ToriRSServer_ServCacheClientIds(
    const struct ToriRSServerCache* cache,
    int kind,
    int32_t** out_ids,
    int* out_count)
{
    int at;
    int count;

    assert(cache);
    assert(out_ids);
    assert(out_count);
    *out_ids = NULL;
    *out_count = 0;
    at = TorirsPack_GroupFilesFind(&cache->client_ids, (uint32_t)kind);
    if( at < 0 )
    {
        fprintf(stderr, "torirsserver: server cache %s: `%s` has no set for config %d\n",
                cache->dir, TORIRSPACK_GROUP_CLIENT_IDS, kind);
        return 0;
    }
    count = TorirsPack_IdsDecode(cache->client_ids.data[at], cache->client_ids.sizes[at], NULL,
                                 0);
    if( count < 0 )
    {
        fprintf(stderr, "torirsserver: server cache %s: `%s` config %d is not an id list\n",
                cache->dir, TORIRSPACK_GROUP_CLIENT_IDS, kind);
        return 0;
    }
    if( count == 0 )
        return 1;
    *out_ids = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)count * sizeof(int32_t));
    assert(*out_ids);
    for( int i = 0; i < count; i++ )
        (*out_ids)[i] = (int32_t)get32(cache->client_ids.data[at] + 4 + 4 * (uint32_t)i);
    *out_count = count;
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

int
ToriRSServer_ServCacheEngineIds(
    struct ToriRSServerCache* cache,
    ToriRSServerServCacheAliasFn visit,
    void* context)
{
    struct TorirsPack_GroupFiles files;
    int index = 0;
    int group = 0;
    int count = 0;
    int line = 0;
    int at = -1;
    size_t pos = 0;
    const char* text;
    size_t length;

    assert(cache);
    assert(cache->disk);
    assert(visit);
    if( !TorirsPack_FindNamedGroup(cache->disk, TORIRSPACK_GROUP_ENGINE_IDS, &index, &group) )
        return 0;
    if( !named_group_load(cache->disk, cache->dir, TORIRSPACK_GROUP_ENGINE_IDS, &files) )
        return -1;
    for( int f = 0; f < files.count; f++ )
    {
        if( files.ids[f] == TORIRSPACK_ENGINE_IDS_FILE )
            at = f;
    }
    if( at < 0 )
    {
        fprintf(stderr, "torirsserver: server cache %s: `%s` has no file %u\n", cache->dir,
                TORIRSPACK_GROUP_ENGINE_IDS, TORIRSPACK_ENGINE_IDS_FILE);
        TorirsPack_GroupFilesFree(&files);
        return -1;
    }
    text = (const char*)files.data[at];
    length = files.sizes[at];
    while( pos < length )
    {
        size_t end = pos;
        char buf[512];
        char* p;
        char* eq;
        char* right;

        while( end < length && text[end] != '\n' )
            end++;
        line++;
        snprintf(buf, sizeof(buf), "%.*s", (int)(end - pos), text + pos);
        pos = end + 1;
        for( p = buf; *p == ' ' || *p == '\t'; p++ )
            ;
        if( *p == '\0' || *p == '\r' || *p == ';' || *p == '#' )
            continue;
        eq = strchr(p, '=');
        if( !eq )
        {
            fprintf(stderr, "torirsserver: server cache %s: `%s` line %d is not "
                            "`<engine name> = <world name>`\n",
                    cache->dir, TORIRSPACK_GROUP_ENGINE_IDS, line);
            count = -1;
            break;
        }
        *eq = '\0';
        for( char* q = eq - 1; q >= p && (*q == ' ' || *q == '\t'); q-- )
            *q = '\0';
        right = eq + 1;
        while( *right == ' ' || *right == '\t' )
            right++;
        for( char* q = right + strlen(right) - 1;
             q >= right && (*q == ' ' || *q == '\t' || *q == '\r'); q-- )
            *q = '\0';
        visit(context, p, right);
        count++;
    }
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
    struct ToriRSServerCache* cache,
    const char* client_dir,
    const char* refusal)
{
    char resolved[1100];
    char err[1600];
    char ours_tag[2 * RSCACHE_PACKSTAMP_TAG_MAX + 8];
    char theirs_tag[2 * RSCACHE_PACKSTAMP_TAG_MAX + 8];
    struct RSCache_PackStamp client;
    uint32_t actual = 0;
    int ok = 1;

    assert(cache);
    assert(client_dir);
    assert(refusal);
    /* The directory the world opens (ToriRSServer_CacheOpen): the one ../
     * fallback, so a server run from src/ checks the cache it serves. */
    ToriRSServer_ServCacheResolveClientDir(client_dir, resolved, sizeof(resolved));
    snprintf(cache->client_dir, sizeof(cache->client_dir), "%s", resolved);
    tag_text(&cache->stamp, ours_tag, sizeof(ours_tag));
    if( !TorirsPack_StampLoadClient(resolved, &client, &actual, err, sizeof(err)) )
    {
        fprintf(stderr,
                "torirsserver: %s: the client cache this server serves "
                "(TORIRSSERVER_CACHE=%s) cannot be checked against the server cache %s: %s.\n"
                "torirsserver:   the server cache's stamp: layout_hash=%016llx master_crc=%08x "
                "tag=%s\n"
                "torirsserver:   serve the client cache the same `torirspack build` wrote "
                "(--client-out)\n",
                refusal, resolved, cache->dir, err, (unsigned long long)cache->stamp.layout_hash,
                cache->stamp.master_crc, ours_tag);
        return 0;
    }
    tag_text(&client, theirs_tag, sizeof(theirs_tag));
    if( !RSCache_PackStampMatch(&cache->stamp, &client) )
    {
        fprintf(stderr,
                "torirsserver: %s: the client cache %s is not the one the server "
                "cache %s was built with:\n"
                "torirsserver:   name         server %s  client %s%s\n"
                "torirsserver:   layout_hash  server %016llx  client %016llx%s\n"
                "torirsserver:   master_crc   server %08x  client %08x%s\n"
                "torirsserver:   tag          server %s  client %s%s\n"
                "torirsserver:   build both with one `torirspack build` and serve its "
                "--client-out\n",
                refusal, resolved, cache->dir, cache->stamp.name, client.name,
                strcmp(cache->stamp.name, client.name) != 0 ? "  DIFFER" : "",
                (unsigned long long)cache->stamp.layout_hash,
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
                "torirsserver: %s: the client cache %s does not have the master "
                "index its stamp names: its reference tables make master_crc %08x, the server "
                "cache %s was built against %08x -- the cache was changed after the build, or "
                "the pack.stamp was copied onto another cache\n",
                refusal, resolved, actual, cache->dir, cache->stamp.master_crc);
        ok = 0;
    }
    if( ok )
        fprintf(stderr,
                "torirsserver: the client cache %s is the server cache's own, built from %s "
                "(layout_hash %016llx, master_crc %08x, tag %s)\n",
                resolved, cache->stamp.name, (unsigned long long)cache->stamp.layout_hash, actual,
                ours_tag);
    return ok;
}

int
ToriRSServer_ServCacheLanesCheck(
    const struct ToriRSServerCache* cache,
    const char* refusal)
{
    char records[1200];
    char scripts[1200];

    assert(cache);
    assert(refusal);
    TorirsPack_LaneListText(&cache->lanes.records, records, sizeof(records));
    if( cache->has_scripts != cache->lanes.has_scripts )
    {
        fprintf(stderr,
                "torirsserver: %s: the server cache %s %s scripts, and its `%s` "
                "group %s which lanes they were compiled with -- a cache this build of "
                "`torirspack` did not write; rebuild it\n",
                refusal, cache->dir, cache->has_scripts ? "packs" : "packs no", TORIRSPACK_GROUP_LANES,
                cache->lanes.has_scripts ? "says" : "does not say");
        return 0;
    }
    if( cache->has_scripts &&
        !TorirsPack_LaneListSameSet(&cache->lanes.records, &cache->lanes.scripts) )
    {
        TorirsPack_LaneListText(&cache->lanes.scripts, scripts, sizeof(scripts));
        fprintf(stderr,
                "torirsserver: %s: the server cache %s's records were composed "
                "with lane(s) %s and its scripts compiled with lane(s) %s: a script would run "
                "against records of another composition. Compile the scripts with the "
                "records' lanes and rebuild the cache\n",
                refusal, cache->dir, records, scripts);
        return 0;
    }
    fprintf(stderr, "torirsserver: the server cache %s was composed with lane(s) %s%s\n",
            cache->dir, records,
            cache->has_scripts ? " (records and scripts; the spawns are checked as they load)"
                               : " (records; it packs no scripts)");
    return 1;
}

void
ToriRSServer_ServCacheRunningStampText(
    char* out,
    size_t cap)
{
    assert(out);
    if( !g_running )
    {
        snprintf(out, cap, "%s", "");
        return;
    }
    snprintf(out, cap, "%016llx:%08x", (unsigned long long)g_running->stamp.layout_hash,
             g_running->stamp.master_crc);
}

int
ToriRSServer_ServCacheWide(
    const struct ToriRSServerCache* cache,
    const char* refusal,
    uint32_t* out_mask)
{
    struct RSCache probe;
    char names[64];

    assert(cache);
    assert(refusal);
    assert(out_mask);
    if( !CacheWide_FromStamp(&cache->stamp, out_mask) )
    {
        fprintf(stderr,
                "torirsserver: %s: the server cache %s's stamp tag `%.*s` is no wide set this "
                "server can read (a newer build's?)\n",
                refusal, cache->dir, (int)cache->stamp.tag_length, (const char*)cache->stamp.tag);
        return 0;
    }
    probe = RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2,
                                       ToriRSServer_CacheRevision(), RSCACHE_QUIRK_NONE);
    if( *out_mask && (!probe.rev || !RSCache_ProfileWiden(&probe, *out_mask)) )
    {
        RSCache_WideName(*out_mask, names, sizeof(names));
        fprintf(stderr,
                "torirsserver: %s: the server cache %s was built with wide ids (%s), and cache "
                "revision %d has no wide forms\n",
                refusal, cache->dir, names, ToriRSServer_CacheRevision());
        return 0;
    }
    return 1;
}
