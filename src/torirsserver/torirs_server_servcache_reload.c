/*
 * The live reload of a server that booted from a server cache
 * (TORIRSSERVER_SERVER_CACHE): ToriRSServer_ServCacheReload, called by
 * ToriRSServer_Reload. docs/PACK_REVCONFIG.md, "Live reload from the server
 * cache", is the contract; in short:
 *
 *   1. The rebuilt pair is read under its locks (the server cache's, then the
 *      client cache's; a build swaps both in holding both exclusive), waiting
 *      at most TORIRSSERVER_RELOAD_LOCK_WAIT_MS (default 5000) for each. A
 *      wait that runs out is a clean refusal: nothing was read.
 *   2. It is checked as a boot checks it: the stamp against the client cache,
 *      the names revision (it must be the running world's: another is a
 *      restart), the freshness of its inputs (a warning; a refusal under
 *      TORIRSSERVER_STALE=refuse, or when the manifest does not read).
 *   3. It is diffed against the running cache (torirs_server_servcache.h,
 *      "The running cache"): every config kind's group, the registers, the
 *      `category` and `stat` name tables, the scripts, the mapspawns groups,
 *      and the client cache's master index. A change the running world cannot
 *      take live (a kind ToriRSServer_ReloadConfigKindLive refuses, a
 *      register, a name table) is RESTART_NEEDED and nothing is applied.
 *   4. Everything that changed is prepared before anything is applied: each
 *      changed loc/npc/obj kind passes ToriRSServer_ContentReloadCheck, the
 *      scripts load into a shadow table and pass ToriRSServer_ScriptsReload's
 *      checks, the mapspawns index decodes. Any
 *      failure is FAILED with the running world untouched.
 *   5. Then, at this tick boundary: the JS5 store (when the client master
 *      changed; the one step that can still fail, so it goes first), the
 *      config kinds, the scripts, the spawns, the world's client cache handle
 *      with the changed squares and CACHE_INVALIDATE to every client, and the
 *      rebuilt cache becomes the running one.
 *
 * Nothing here reads today's server pack, a script pack or `.spawn` text.
 */
#include "torirs_server.h"
#include "torirs_server_boot.h"
#include "torirs_server_content.h"
#include "torirs_server_control.h"
#include "torirs_server_packcheck.h"
#include "torirs_server_servcache.h"
#include "torirs_server_revconfig.h"
#include "torirs_server_servpack.h"
#include "torirs_server_session.h"
#include "torirs_mapspawns.h"
#include "torirs_pack_lock.h"

#include "mem/torirs_mem.h"
#include "torirspack/torirspack_format.h"

#include "archive.h"
#include "datatypes/dat2_configs.h"
#include "dat2disk.h"
#include "datatypes/mapsquares.h"
#include "reference_table.h"
#include "rscache_serverpack.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RELOAD_LOCK_WAIT_MS_DEFAULT 5000

static int
reload_lock_wait_ms(void)
{
    const char* env = getenv("TORIRSSERVER_RELOAD_LOCK_WAIT_MS");

    if( env && env[0] )
        return atoi(env);
    return RELOAD_LOCK_WAIT_MS_DEFAULT;
}

/* Two reference tables list the same archives with the same CRCs and
 * versions. Either may be NULL (no such index). */
static int
table_same(
    const struct RSCache_ReferenceTable* a,
    const struct RSCache_ReferenceTable* b)
{
    int count;

    if( !a || !b )
        return !a && !b;
    count = a->archive_count > b->archive_count ? a->archive_count : b->archive_count;
    for( int id = 0; id < count; id++ )
    {
        int in_a = RSCache_ReferenceTableHasArchive(a, id);
        int in_b = RSCache_ReferenceTableHasArchive(b, id);

        if( in_a != in_b )
            return 0;
        if( in_a && (RSCache_ReferenceTableCrc(a, id) != RSCache_ReferenceTableCrc(b, id) ||
                     RSCache_ReferenceTableVersion(a, id) !=
                         RSCache_ReferenceTableVersion(b, id)) )
            return 0;
    }
    return 1;
}

/* One archive of `table` as (present, crc, version); absent for a NULL table
 * or an id past its end. */
static int
archive_same(
    const struct RSCache_ReferenceTable* a,
    const struct RSCache_ReferenceTable* b,
    int id)
{
    int in_a = a && id < a->archive_count && RSCache_ReferenceTableHasArchive(a, id);
    int in_b = b && id < b->archive_count && RSCache_ReferenceTableHasArchive(b, id);

    if( in_a != in_b )
        return 0;
    if( !in_a )
        return 1;
    return RSCache_ReferenceTableCrc(a, id) == RSCache_ReferenceTableCrc(b, id) &&
           RSCache_ReferenceTableVersion(a, id) == RSCache_ReferenceTableVersion(b, id);
}

/* A named group of each cache holds the same bytes (by its CRC and version);
 * a group neither has is the same. */
static int
named_group_same(
    struct ToriRSServerCache* a,
    struct ToriRSServerCache* b,
    const char* name)
{
    int a_index = -1;
    int a_group = -1;
    int b_index = -1;
    int b_group = -1;
    int in_a = TorirsPack_FindNamedGroup(a->disk, name, &a_index, &a_group);
    int in_b = TorirsPack_FindNamedGroup(b->disk, name, &b_index, &b_group);
    const struct RSCache_ReferenceTable* ta;
    const struct RSCache_ReferenceTable* tb;

    if( in_a != in_b )
        return 0;
    if( !in_a )
        return 1;
    ta = RSCache_Dat2DiskReferenceTable(a->disk, a_index);
    tb = RSCache_Dat2DiskReferenceTable(b->disk, b_index);
    if( !ta || !tb )
        return 0;
    return RSCache_ReferenceTableCrc(ta, a_group) == RSCache_ReferenceTableCrc(tb, b_group) &&
           RSCache_ReferenceTableVersion(ta, a_group) ==
               RSCache_ReferenceTableVersion(tb, b_group);
}

/* The scripts index a cache's `scripts` group names; -1 when it has none. */
static int
scripts_index(struct ToriRSServerCache* cache)
{
    struct TorirsPack_GroupFiles info;
    int index = 0;
    int group = 0;
    int at;
    int answer = -1;

    if( !TorirsPack_FindNamedGroup(cache->disk, TORIRSPACK_GROUP_SCRIPTS, &index, &group) ||
        !TorirsPack_GroupFilesLoad(cache->disk, index, group, &info) )
        return -1;
    at = TorirsPack_GroupFilesFind(&info, TORIRSPACK_SCRIPTS_FILE_INDEX);
    if( at >= 0 && info.sizes[at] == 4 )
        answer = (int)((uint32_t)info.data[at][0] << 24 | (uint32_t)info.data[at][1] << 16 |
                       (uint32_t)info.data[at][2] << 8 | info.data[at][3]);
    TorirsPack_GroupFilesFree(&info);
    return answer;
}

static int
scripts_same(
    struct ToriRSServerCache* a,
    struct ToriRSServerCache* b)
{
    int ia = scripts_index(a);
    int ib = scripts_index(b);

    if( !named_group_same(a, b, TORIRSPACK_GROUP_SCRIPTS) || ia != ib )
        return 0;
    if( ia < 0 )
        return 1;
    return table_same(RSCache_Dat2DiskReferenceTable(a->disk, ia),
                      RSCache_Dat2DiskReferenceTable(b->disk, ib));
}

/* One client cache index's changed archives. */
struct ClientIndexDiff
{
    int index;
    int count;
    int* archives;
};

struct ClientDiff
{
    int index_count;
    struct ClientIndexDiff indexes[RSCACHE_DAT2_DISK_TABLE_CAPACITY];
    int archive_total;
};

static void
client_diff_free(struct ClientDiff* diff)
{
    for( int i = 0; i < diff->index_count; i++ )
        ToriMem_Free(ToriMem_ServerNet(), diff->indexes[i].archives);
    memset(diff, 0, sizeof(*diff));
}

/* Every archive of every index that differs between the world's client cache
 * and the rebuilt one. */
static void
client_diff(
    struct RSCache_Dat2Disk* old_disk,
    struct RSCache_Dat2Disk* new_disk,
    struct ClientDiff* diff)
{
    memset(diff, 0, sizeof(*diff));
    for( int index = 0; index < RSCACHE_DAT2_DISK_TABLE_CAPACITY; index++ )
    {
        const struct RSCache_ReferenceTable* a =
            old_disk ? RSCache_Dat2DiskReferenceTable(old_disk, index) : NULL;
        const struct RSCache_ReferenceTable* b = RSCache_Dat2DiskReferenceTable(new_disk, index);
        struct ClientIndexDiff* out;
        int count;

        if( !a && !b )
            continue;
        count = (a ? a->archive_count : 0) > (b ? b->archive_count : 0)
                    ? (a ? a->archive_count : 0)
                    : (b ? b->archive_count : 0);
        out = &diff->indexes[diff->index_count];
        out->index = index;
        for( int id = 0; id < count; id++ )
        {
            if( archive_same(a, b, id) )
                continue;
            if( !out->archives )
            {
                out->archives = ToriMem_Alloc(ToriMem_ServerNet(), (size_t)count * sizeof(int));
                assert(out->archives);
            }
            out->archives[out->count++] = id;
        }
        if( out->count > 0 )
        {
            diff->archive_total += out->count;
            diff->index_count++;
        }
    }
}

/* The map squares of the maps index's changed archives: by their name hash
 * (`m<x>_<z>` / `l<x>_<z>`, as rscache finds them), or for an unnamed archive
 * by its region id. Into `xs`/`zs` (heap, the caller's), deduplicated. */
static int
client_diff_squares(
    struct RSCache_Dat2Disk* old_disk,
    struct RSCache_Dat2Disk* new_disk,
    const struct ClientDiff* diff,
    int** out_xs,
    int** out_zs)
{
    const struct ClientIndexDiff* maps = NULL;
    /* By the world's profile: the rebuilt handle is opened bare (it takes
     * the profile when the world adopts it, after this), and a bare handle
     * has no maps table id, so no edited square was ever re-read. */
    struct RSCache const profile = ToriRSServer_CacheProfile();
    int table_id = RSCache_Dat2DiskTableForGame(profile.game, RSCACHE_DAT2_TABLE_MAPS);
    const struct RSCache_ReferenceTable* tables[2];
    int* hashes;
    int hash_count = 0;
    uint8_t* hit;
    int count = 0;

    *out_xs = NULL;
    *out_zs = NULL;
    for( int i = 0; i < diff->index_count; i++ )
        if( diff->indexes[i].index == table_id )
            maps = &diff->indexes[i];
    if( !maps )
        return 0;
    tables[0] = old_disk ? RSCache_Dat2DiskReferenceTable(old_disk, table_id) : NULL;
    tables[1] = RSCache_Dat2DiskReferenceTable(new_disk, table_id);
    hashes = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)maps->count * 2 * sizeof(int));
    assert(hashes);
    hit = ToriMem_Calloc(ToriMem_ServerWorld(), 256 * 256, 1);
    assert(hit);
    for( int i = 0; i < maps->count; i++ )
    {
        int id = maps->archives[i];

        for( int t = 0; t < 2; t++ )
        {
            int name;

            if( !tables[t] || id >= tables[t]->archive_count ||
                !RSCache_ReferenceTableHasArchive(tables[t], id) )
                continue;
            name = RSCache_ReferenceTableIdentifier(tables[t], id);
            if( name != 0 )
                hashes[hash_count++] = name;
            else
            {
                struct RSCache_MapSquareCoord coord;

                RSCache_MapSquareCoord(&coord, id);
                if( coord.map_x >= 0 && coord.map_x < 256 && coord.map_z >= 0 &&
                    coord.map_z < 256 )
                    hit[coord.map_x * 256 + coord.map_z] = 1;
            }
        }
    }
    if( hash_count > 0 )
    {
        /* Once per reload that changed a map archive: 2 x 65536 short hashes. */
        for( int x = 0; x < 256; x++ )
            for( int z = 0; z < 256; z++ )
            {
                char name[16];
                int m;
                int l;

                snprintf(name, sizeof(name), "m%d_%d", x, z);
                m = RSCache_ArchiveNameHashDat2(name);
                snprintf(name, sizeof(name), "l%d_%d", x, z);
                l = RSCache_ArchiveNameHashDat2(name);
                for( int h = 0; h < hash_count; h++ )
                    if( hashes[h] == m || hashes[h] == l )
                        hit[x * 256 + z] = 1;
            }
    }
    for( int i = 0; i < 256 * 256; i++ )
        count += hit[i];
    if( count > 0 )
    {
        int at = 0;

        *out_xs = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)count * sizeof(int));
        *out_zs = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)count * sizeof(int));
        assert(*out_xs);
        assert(*out_zs);
        for( int i = 0; i < 256 * 256; i++ )
            if( hit[i] )
            {
                (*out_xs)[at] = i / 256;
                (*out_zs)[at] = i % 256;
                at++;
            }
    }
    ToriMem_Free(ToriMem_ServerWorld(), hashes);
    ToriMem_Free(ToriMem_ServerWorld(), hit);
    return count;
}

/* Everything a reload prepares before it applies anything. */
struct ServCacheReloadPlan
{
    struct ToriRSServerCache* cache;
    struct RSCache_ServerPack pack;
    int pack_open;
    int kinds[TORIRSSERVER_SERVCACHE_KINDS];
    int kind_count;
    struct SSVM_Provider* shadow;
    int scripts_changed;
    int scripts_differ;
    struct ToriRSServerSpawnsStaged* spawns;
    int client_changed;
    /** The rebuilt pair's client cache is another folder than the running
     *  one's: the world's handle and the JS5 store move to it even when its
     *  master index is the same, so nothing holds the old folder open. */
    int client_moved;
    struct ClientDiff client;
};

static void
plan_free(struct ServCacheReloadPlan* plan)
{
    if( plan->pack_open )
        ToriRSServer_ServPackCloseCache(&plan->pack);
    ToriRSServer_ScriptsReloadDiscard(plan->shadow);
    ToriRSServer_ContentSpawnsStagedFree(plan->spawns);
    client_diff_free(&plan->client);
    if( plan->cache )
    {
        ToriRSServer_ServCacheClose(plan->cache);
        free(plan->cache);
    }
    memset(plan, 0, sizeof(*plan));
}

static void
refuse(
    struct ToriRSServerReloadResult* result,
    const char* fmt,
    ...) __attribute__((format(printf, 2, 3)));

/* A FAILED reload: one line saying why, ending in what the world still runs. */
static void
refuse(
    struct ToriRSServerReloadResult* result,
    const char* fmt,
    ...)
{
    char line[TORIRSSERVER_RELOAD_LINE_MAX];
    va_list args;

    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    ToriRSServer_ReloadLine(result, "%s", line);
    ToriRSServer_ReloadLine(result, "nothing applied: the world runs the cache it ran before");
    result->status = TORIRSSERVER_RELOAD_FAILED;
}

/* Steps 1-4: check and diff the rebuilt pair, and prepare every change.
 * 1 with `plan` ready to apply (or holding nothing to apply), 0 after the
 * result says why (FAILED or RESTART_NEEDED). */
static int
reload_prepare(
    struct ToriRSServer* srv,
    struct ToriRSServerCache* running,
    const char* dir,
    const char* client_dir,
    struct ServCacheReloadPlan* plan,
    struct ToriRSServerReloadResult* result)
{
    struct ToriRSServerCache* cache;
    char why[TORIRSSERVER_RELOAD_LINE_MAX];
    int restart = 0;

    cache = calloc(1, sizeof(*cache));
    assert(cache);
    plan->cache = cache;
    if( !ToriRSServer_ServCacheOpen(cache, dir) )
    {
        refuse(result, "the server cache %s does not open (see the server log)", dir);
        return 0;
    }
    if( !ToriRSServer_ServCacheStampCheck(cache, client_dir, "RELOAD REFUSED") )
    {
        refuse(result,
               "the server cache %s is not the client cache %s's pair (stamp; see the server "
               "log): rebuild both with one `torirspack build`",
               dir, client_dir);
        return 0;
    }
    {
        struct RSCache running_profile = ToriRSServer_CacheProfile();
        uint32_t const running_wide = RSCache_ProfileWide(&running_profile);
        uint32_t wide = 0;

        if( !ToriRSServer_ServCacheWide(cache, "RELOAD REFUSED", &wide) )
        {
            refuse(result, "the server cache %s's wide-id set does not read (see the server log)",
                   dir);
            return 0;
        }
        /* Every client's codecs and the wire follow the set: a change is a
         * new world, not a reload. */
        if( wide != running_wide )
        {
            refuse(result,
                   "the server cache %s was built with another [ids] wide set than the running "
                   "world's: restart",
                   dir);
            return 0;
        }
    }
    if( !ToriRSServer_RevconfigLayoutCheckNow(cache->stamp.layout_hash, dir, "RELOAD REFUSED") )
    {
        refuse(result,
               "the rebuilt server cache %s was not built from the pack revconfig the server "
               "revconfig names (see the server log)",
               dir);
        return 0;
    }
    if( strcmp(running->names.rev, cache->names.rev) != 0 )
    {
        refuse(result,
               "the rebuilt cache's records use the name tables of `%s`; the running world's "
               "`%s`. Another revision's names are a restart, not a reload",
               cache->names.rev[0] ? cache->names.rev : "(the tree's)",
               running->names.rev[0] ? running->names.rev : "(the tree's)");
        return 0;
    }
    {
        int stale = ToriRSServer_ServCacheInputsCheck(cache, ToriRSServer_BootContentDir());

        if( stale < 0 )
        {
            refuse(result, "the rebuilt cache carries no input manifest this server can read");
            return 0;
        }
        if( stale > 0 && ToriRSServer_PackStaleRefuses() )
        {
            refuse(result,
                   "the rebuilt cache is STALE: %d input(s) changed since it was built "
                   "(TORIRSSERVER_STALE=refuse; the server log names them)",
                   stale);
            return 0;
        }
        if( stale > 0 )
            ToriRSServer_ReloadLine(result,
                                    "freshness: %d input(s) changed since the build (the server "
                                    "log names them); reloaded as built",
                                    stale);
        else
            ToriRSServer_ReloadLine(result, "freshness: every input as built");
    }

    /* What the running world reads at boot only. */
    if( !named_group_same(running, cache, TORIRSPACK_GROUP_FIELDS) )
    {
        ToriRSServer_ReloadRestart(result, "the field registers (`fields`) changed: the band "
                                           "bindings are made at boot");
        restart = 1;
    }
    if( !named_group_same(running, cache, "category") )
    {
        ToriRSServer_ReloadRestart(result, "the `category` name table changed: read at boot with "
                                           "the content symbols");
        restart = 1;
    }
    if( !named_group_same(running, cache, "stat") )
    {
        ToriRSServer_ReloadRestart(result, "the `stat` name table changed: read at boot with the "
                                           "content symbols");
        restart = 1;
    }
    {
        const struct RSCache_ReferenceTable* a =
            RSCache_Dat2DiskReferenceTable(running->disk, TORIRSSERVER_SERVCACHE_CONFIG_INDEX);
        const struct RSCache_ReferenceTable* b =
            RSCache_Dat2DiskReferenceTable(cache->disk, TORIRSSERVER_SERVCACHE_CONFIG_INDEX);

        for( int kind = 0; kind < TORIRSSERVER_SERVCACHE_KINDS; kind++ )
        {
            if( archive_same(a, b, kind) )
                continue;
            if( !ToriRSServer_ReloadConfigKindLive(kind, why, sizeof(why)) )
            {
                ToriRSServer_ReloadRestart(result, "config kind %d changed: %s", kind, why);
                restart = 1;
                continue;
            }
            plan->kinds[plan->kind_count++] = kind;
        }
    }
    if( restart )
    {
        ToriRSServer_ReloadLine(result,
                                "nothing applied: the rebuilt cache changes what this world reads "
                                "at boot only; restart the server on it");
        result->status = TORIRSSERVER_RELOAD_RESTART_NEEDED;
        return 0;
    }

    /* The client half: the world's handle and the JS5 store are the booted
     * pair's until this reload swaps them. */
    plan->client_changed = cache->stamp.master_crc != running->stamp.master_crc;
    plan->client_moved = strcmp(cache->client_dir, running->client_dir) != 0;
    if( plan->client_changed || plan->client_moved )
    {
        if( !ToriRSServer_ServCacheOpenClient(cache) )
        {
            refuse(result, "the rebuilt client cache %s does not open", cache->client_dir);
            return 0;
        }
        client_diff(srv->cache, cache->client_disk, &plan->client);
    }

    /* Each changed kind the way its reload will take it, before any is. */
    ToriRSServer_ServPackOpenCache(&plan->pack, cache);
    plan->pack_open = 1;
    for( int k = 0; k < plan->kind_count; k++ )
    {
        int kind = plan->kinds[k];

        if( kind != RSCACHE_DAT2_CONFIG_KIND_LOCS && kind != RSCACHE_DAT2_CONFIG_KIND_NPC &&
            kind != RSCACHE_DAT2_CONFIG_KIND_OBJECT )
            continue;
        if( !ToriRSServer_ContentReloadCheck(&plan->pack, kind, why, sizeof(why)) )
        {
            refuse(result, "config kind %d of the rebuilt cache would not load: %s", kind, why);
            return 0;
        }
    }

    plan->scripts_differ = cache->has_scripts && !scripts_same(running, cache);
    if( plan->scripts_differ &&
        !ToriRSServer_ScriptsReloadPrepare(srv, cache, &plan->shadow, &plan->scripts_changed,
                                           why, sizeof(why)) )
    {
        refuse(result, "scripts: %s", why);
        return 0;
    }

    if( !named_group_same(running, cache, TORIRS_MAPSPAWNS_GROUP) ||
        !named_group_same(running, cache, TORIRS_MAPSPAWNS_GROUP_SQUARES) )
    {
        char spawn_why[1400];

        plan->spawns = ToriRSServer_ContentSpawnsStage(cache, spawn_why, sizeof(spawn_why));
        if( !plan->spawns )
        {
            refuse(result, "spawns: %s", spawn_why);
            return 0;
        }
    }
    return 1;
}

/* Step 5: apply the plan. Only the JS5 store can still refuse, and it goes
 * first. */
static int
reload_apply(
    struct ToriRSServer* srv,
    struct ServCacheReloadPlan* plan,
    struct ToriRSServerReloadResult* result)
{
    char why[TORIRSSERVER_RELOAD_LINE_MAX];
    int failed = 0;

    /* The JS5 store first, at this tick boundary: the CACHE_INVALIDATE below
     * goes to clients that, asking again, are served the new folder. */
    if( (plan->client_moved && !ToriRSServer_SessionJs5Switch(plan->cache->client_dir)) ||
        (!plan->client_moved && plan->client_changed && !ToriRSServer_SessionJs5Reload()) )
    {
        refuse(result, "the JS5 store does not re-validate on the rebuilt client cache %s",
               plan->cache->client_dir);
        return 0;
    }

    for( int k = 0; k < plan->kind_count; k++ )
    {
        int answer = ToriRSServer_ReloadConfigKind(srv, &plan->pack, plan->kinds[k], why,
                                                   sizeof(why));

        /* Checked above: a -1 here is a loader that refused what its check
         * passed, after the kinds before it were applied. Said, not hidden. */
        if( answer < 0 )
            failed = 1;
        else
            result->groups_replaced++;
        ToriRSServer_ReloadLine(result, "config: kind %d %s%s%s", plan->kinds[k],
                                answer < 0 ? "FAILED to load after its check passed"
                                           : "replaced",
                                why[0] ? ": " : "", why);
    }
    if( plan->kind_count == 0 )
        ToriRSServer_ReloadLine(result, "config: no record changed");

    if( plan->shadow )
    {
        ToriRSServer_ScriptsReloadCommit(srv, plan->shadow, plan->scripts_changed,
                                         plan->cache->dir);
        plan->shadow = NULL;
        result->scripts_swapped = plan->scripts_changed;
        ToriRSServer_ReloadLine(result, "scripts: %d changed, swapped in", plan->scripts_changed);
    }
    else
        ToriRSServer_ReloadLine(result, "scripts: none changed%s",
                                plan->scripts_differ ? " (the index was rewritten, no body differs)"
                                                     : "");

    if( plan->spawns )
    {
        result->spawns_changed = ToriRSServer_WorldReloadSpawnsStaged(srv, plan->spawns);
        plan->spawns = NULL;
        ToriRSServer_ReloadLine(result, "spawns: %d added or removed", result->spawns_changed);
    }
    else
        ToriRSServer_ReloadLine(result, "spawns: the mapspawns index is unchanged");

    if( plan->client_moved && !plan->client_changed )
    {
        /* The same client cache in a new folder: the world's handle moves to
         * it (the old one closes), nobody is owed an invalidation. */
        ToriRSServer_CacheAdopt(srv, ToriRSServer_ServCacheTakeClient(plan->cache),
                                plan->cache->client_dir);
        ToriRSServer_WorldSetCacheDir(plan->cache->client_dir);
        ToriRSServer_ReloadLine(result, "client cache: unchanged (master index %08x), now served from %s",
                                (unsigned)plan->cache->stamp.master_crc, plan->cache->client_dir);
    }
    else if( plan->client_changed )
    {
        struct RSCache_Dat2Disk* old_disk = srv->cache;
        int* xs = NULL;
        int* zs = NULL;
        int square_count;

        /* The squares are found against both tables before the old handle
         * goes. */
        square_count = client_diff_squares(old_disk, plan->cache->client_disk, &plan->client,
                                           &xs, &zs);
        ToriRSServer_CacheAdopt(srv, ToriRSServer_ServCacheTakeClient(plan->cache),
                                plan->cache->client_dir);
        if( plan->client_moved )
            ToriRSServer_WorldSetCacheDir(plan->cache->client_dir);
        if( square_count > 0 )
            result->squares_reloaded = ToriRSServer_WorldReloadSquaresHeld(srv, xs, zs, square_count);
        ToriMem_Free(ToriMem_ServerWorld(), xs);
        ToriMem_Free(ToriMem_ServerWorld(), zs);
        for( int i = 0; i < plan->client.index_count; i++ )
        {
            const struct ClientIndexDiff* d = &plan->client.indexes[i];

            for( int p = 0; p < srv->player_count; p++ )
            {
                struct ToriRSServerPlayer* player = &srv->players[p];

                if( !player->active )
                    continue;
                if( ToriRSServer_SendCacheInvalidate(player, d->index, d->archives, d->count) )
                    result->clients_invalidated++;
            }
        }
        ToriRSServer_ReloadLine(result,
                                "client cache: master index %08x -> %08x, %d archive(s) in %d "
                                "index(es) invalidated, %d send(s), %d square(s) re-read",
                                (unsigned)ToriRSServer_ServCacheRunning()->stamp.master_crc,
                                (unsigned)plan->cache->stamp.master_crc,
                                plan->client.archive_total, plan->client.index_count,
                                result->clients_invalidated, result->squares_reloaded);
    }
    else
        ToriRSServer_ReloadLine(result, "client cache: unchanged (master index %08x)",
                                (unsigned)plan->cache->stamp.master_crc);

    if( plan->pack_open )
    {
        ToriRSServer_ServPackCloseCache(&plan->pack);
        plan->pack_open = 0;
    }
    ToriRSServer_ServCacheSetRunning(plan->cache);
    plan->cache = NULL;
    return !failed;
}

void
ToriRSServer_ServCacheReload(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request,
    struct ToriRSServerReloadResult* result)
{
    struct ToriRSServerCache* running = ToriRSServer_ServCacheRunning();
    const char* dir;
    const char* client_dir;
    struct ServCacheReloadPlan plan;
    int wait_ms = reload_lock_wait_ms();
    int timed_out = 0;
    long lock;
    long client_lock;

    assert(srv);
    assert(request);
    assert(result);
    memset(&plan, 0, sizeof(plan));
    result->status = TORIRSSERVER_RELOAD_OK;
    if( !running )
    {
        refuse(result, "%s is set but this world did not boot from a server cache",
               TORIRSSERVER_SERVCACHE_ENV);
        return;
    }
    /* A pair is one build: half of one named and the other half left to be
     * the running one's is two builds. */
    if( !request->server_cache_dir[0] != !request->client_cache_dir[0] )
    {
        refuse(result, "the reload names %s%s but not its %s: a pair is switched whole",
               request->server_cache_dir[0] ? "the server cache " : "the client cache ",
               request->server_cache_dir[0] ? request->server_cache_dir : request->client_cache_dir,
               request->server_cache_dir[0] ? "client cache" : "server cache");
        return;
    }
    /* Named (an editor builds each pair into a folder of its own): switch to
     * it. Not named: the running pair's folders, re-read in place. */
    dir = request->server_cache_dir[0] ? request->server_cache_dir : running->dir;
    client_dir = request->client_cache_dir[0] ? request->client_cache_dir : running->client_dir;
    if( strcmp(dir, running->dir) != 0 )
        ToriRSServer_ReloadLine(result, "server cache: switching from %s to %s and %s%s",
                                running->dir, dir, client_dir,
                                request->script_dir[0] || request->group_count ||
                                        request->square_count || request->spawn_count
                                    ? " (the request's rows are not read: the pair is the unit)"
                                    : "");
    else
        ToriRSServer_ReloadLine(result, "server cache: re-reading %s and %s whole%s", dir,
                                client_dir,
                                request->script_dir[0] || request->group_count ||
                                        request->square_count || request->spawn_count
                                    ? " (the request's rows are not read: the rebuilt pair is "
                                      "the unit)"
                                    : "");

    lock = ToriRSServer_PackLockSharedWithin(dir, wait_ms, &timed_out);
    if( timed_out )
    {
        refuse(result, "a build held %s for more than %d ms; try the reload again", dir, wait_ms);
        return;
    }
    client_lock = ToriRSServer_PackLockSharedWithin(client_dir, wait_ms, &timed_out);
    if( timed_out )
    {
        ToriRSServer_PackUnlock(lock);
        refuse(result, "a build held %s for more than %d ms; try the reload again", client_dir,
               wait_ms);
        return;
    }

    if( reload_prepare(srv, running, dir, client_dir, &plan, result) )
    {
        if( !reload_apply(srv, &plan, result) && result->status == TORIRSSERVER_RELOAD_OK )
            result->status = TORIRSSERVER_RELOAD_FAILED;
    }
    plan_free(&plan);
    ToriRSServer_PackUnlock(client_lock);
    ToriRSServer_PackUnlock(lock);
}
