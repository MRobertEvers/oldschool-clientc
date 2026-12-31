/*
 * The live reload of a server that booted from a server cache
 * (TORIRSSERVER_SERVER_CACHE): ToriRSServer_ServCacheReload, called by
 * ToriRSServer_Reload, and the same reload prepared off the tick
 * (ToriRSServer_ServCacheReloadBegin), which the control link uses.
 * docs/PACK_REVCONFIG.md, "Live reload from the server cache", is the
 * contract; in short:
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
 *      checks, the client cache's changed archives and the squares they hold
 *      are listed, the mapspawns index decodes. Any failure is FAILED with the
 *      running world untouched.
 *   5. Then, at a tick boundary: the JS5 store (when the client master
 *      changed; the one step that can still fail, so it goes first), the
 *      config kinds, the scripts, the spawns, the world's client cache handle
 *      with the changed squares and CACHE_INVALIDATE to every client, and the
 *      rebuilt cache becomes the running one.
 *
 * Steps 1-4 run on a worker thread of their own (one job at a time, the
 * control link queues the rest); step 5 runs on the tick that finds the job
 * prepared. The synchronous ToriRSServer_ServCacheReload (the tests, a tool
 * between ticks) runs the same job on its caller's thread.
 *
 * THE LOCKING RULE. The tick never waits on a lock.
 *   - The tick, when the job starts (reload_job_begin): copies into the job
 *     everything of the running world steps 1-4 read -- the running pair's
 *     folders, its names revision, master CRC and wide-id set, the maps index
 *     id, and the reference tables of the running server cache and of the
 *     world's client cache handle (struct DiskSnap) -- then starts the worker.
 *   - The worker owns the job while `done` is 0: the pack locks it takes, the
 *     rebuilt pair it opens, the plan, the job's result lines. It reads the
 *     running world only through those copies: never srv->cache, the running
 *     ToriRSServerCache's disk, the JS5 store, a player or an npc.
 *   - The hand-off is one int, `done`: the worker's last access to the job is
 *     a release store of 1, the tick's poll (ToriRSServer_ServCacheReloadReady,
 *     once per tick) an acquire load. No mutex, no condition, no join: the
 *     thread is detached. From `done` on the job is the tick's, which applies
 *     it (ToriRSServer_ServCacheReloadFinish) and releases the locks.
 *   - ToriRSServer_ReloadTickLockWaits counts every time a thread other than
 *     the worker did wait on a reload's lock or preparation: the synchronous
 *     ToriRSServer_ServCacheReload, a platform with no threads, a shutdown
 *     that drains a preparing job. A world whose reloads all came over the
 *     control link reads 0, and each reload's answer says so.
 *   What the worker still reads of shared state, and why that is safe:
 *     - the running script table (srv->scripts), when one ran at the start:
 *       swapped only by a reload's commit (this job's, one at a time) and
 *       freed only by ToriRSServer_ScriptsFree, which drains the job first
 *       (ToriRSServer_ReloadDrain); nothing writes a loaded table in place;
 *     - the content tables the loc/npc/obj check decodes against (the field
 *       registers, the pack profile) and the npc table the reserved-queue
 *       check reads: written at boot and by a reload's apply only;
 *     - the server-pack bindings (ToriRSServer_ServPackOpenCache) and the
 *       revconfig's layout hash (ToriRSServer_RevconfigLayoutCheckNow):
 *       touched by the boot and the reload only;
 *     - the crc32 tables rscache fills on first use: filled at boot.
 *   What stays on the tick because it writes shared state: staging the
 *   spawns (ToriRSServer_ContentSpawnsStage interns world event names into
 *   the table the tick reads), and the scripts' prepare when a login loaded
 *   the first script table while the job prepared (no table ran at the start,
 *   so the worker compared none). Both run first in step 5, before anything
 *   is applied, so their refusal still leaves the world untouched.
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

#include "devstore/devstore.h"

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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#if !defined(__EMSCRIPTEN__)
#include <pthread.h>
#endif
#endif

#define RELOAD_LOCK_WAIT_MS_DEFAULT 5000
/* The worker's stack: the loaders keep a few KB of reasons and paths on it;
 * a platform default can be as small as 1 MB. */
#define RELOAD_WORKER_STACK (16u * 1024u * 1024u)

/* A monotonic clock in milliseconds, for the reload's timings. */
static double
reload_now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER freq;
    LARGE_INTEGER now;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

static void
reload_sleep_ms(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;

    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

static int
reload_lock_wait_ms(void)
{
    const char* env = getenv("TORIRSSERVER_RELOAD_LOCK_WAIT_MS");

    if( env && env[0] )
        return atoi(env);
    return RELOAD_LOCK_WAIT_MS_DEFAULT;
}

/* See the locking rule above. */
static long g_tick_lock_waits;

static void
tick_lock_waited(void)
{
    __atomic_add_fetch(&g_tick_lock_waits, 1, __ATOMIC_RELAXED);
}

long
ToriRSServer_ReloadTickLockWaits(void)
{
    return __atomic_load_n(&g_tick_lock_waits, __ATOMIC_RELAXED);
}

/* ------------------------------------------------------------------ */
/* Reference tables, copied                                            */
/* ------------------------------------------------------------------ */

/* What the diff reads of one reference table: copied on the thread that owns
 * the disk, so the other never touches it (a disk loads its tables lazily and
 * reads through FILE handles). */
struct TableSnap
{
    int present;
    /** RSCACHE_REFTABLE_FLAG_IDENTIFIERS: groups are found by name. */
    int identifiers;
    int archive_count;
    uint8_t* has;
    int* crc;
    int* version;
    int* ident;
};

struct DiskSnap
{
    struct TableSnap tables[RSCACHE_DAT2_DISK_TABLE_CAPACITY];
};

static void
snap_take(
    struct RSCache_Dat2Disk* disk,
    struct DiskSnap* out)
{
    assert(disk);
    assert(out);
    memset(out, 0, sizeof(*out));
    for( int t = 0; t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        const struct RSCache_ReferenceTable* table = RSCache_Dat2DiskReferenceTable(disk, t);
        struct TableSnap* s = &out->tables[t];
        int count;

        if( !table )
            continue;
        count = table->archive_count > 0 ? table->archive_count : 0;
        s->present = 1;
        s->identifiers = (table->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS) != 0;
        s->archive_count = count;
        s->has = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)count + 1, 1);
        s->crc = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)count + 1, sizeof(int));
        s->version = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)count + 1, sizeof(int));
        s->ident = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)count + 1, sizeof(int));
        assert(s->has);
        assert(s->crc);
        assert(s->version);
        assert(s->ident);
        for( int id = 0; id < count; id++ )
        {
            if( !RSCache_ReferenceTableHasArchive(table, id) )
                continue;
            s->has[id] = 1;
            s->crc[id] = RSCache_ReferenceTableCrc(table, id);
            s->version[id] = RSCache_ReferenceTableVersion(table, id);
            s->ident[id] = RSCache_ReferenceTableIdentifier(table, id);
        }
    }
}

static void
snap_free(struct DiskSnap* snap)
{
    if( !snap )
        return;
    for( int t = 0; t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), snap->tables[t].has);
        ToriMem_Free(ToriMem_ServerContent(), snap->tables[t].crc);
        ToriMem_Free(ToriMem_ServerContent(), snap->tables[t].version);
        ToriMem_Free(ToriMem_ServerContent(), snap->tables[t].ident);
    }
    memset(snap, 0, sizeof(*snap));
}

static int
snap_has(
    const struct TableSnap* table,
    int id)
{
    return table->present && id >= 0 && id < table->archive_count && table->has[id];
}

/* One archive of two tables is the same (present in both with the same CRC
 * and version, or in neither). */
static int
archive_same(
    const struct TableSnap* a,
    const struct TableSnap* b,
    int id)
{
    int in_a = snap_has(a, id);
    int in_b = snap_has(b, id);

    if( in_a != in_b )
        return 0;
    if( !in_a )
        return 1;
    return a->crc[id] == b->crc[id] && a->version[id] == b->version[id];
}

/* TorirsPack_FindNamedGroup over a copy. */
static int
snap_find_named(
    const struct DiskSnap* snap,
    const char* name,
    int* out_index,
    int* out_group)
{
    int32_t hash = (int32_t)RSCache_ArchiveNameHashDat2((char*)(uintptr_t)name);

    for( int t = 0; t < RSCACHE_DAT2_DISK_TABLE_CAPACITY; t++ )
    {
        const struct TableSnap* table = &snap->tables[t];

        if( !table->present || !table->identifiers )
            continue;
        for( int g = 0; g < table->archive_count; g++ )
        {
            if( table->has[g] && table->ident[g] == hash )
            {
                *out_index = t;
                *out_group = g;
                return 1;
            }
        }
    }
    return 0;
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
    const struct DiskSnap* old_snap,
    const struct DiskSnap* new_snap,
    struct ClientDiff* diff)
{
    memset(diff, 0, sizeof(*diff));
    for( int index = 0; index < RSCACHE_DAT2_DISK_TABLE_CAPACITY; index++ )
    {
        const struct TableSnap* a = &old_snap->tables[index];
        const struct TableSnap* b = &new_snap->tables[index];
        struct ClientIndexDiff* out;
        int count;

        if( !a->present && !b->present )
            continue;
        count = a->archive_count > b->archive_count ? a->archive_count : b->archive_count;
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
 * by its region id. Into `xs`/`zs` (heap, the caller's), deduplicated.
 * `table_id` is the maps index by the world's profile: the rebuilt handle is
 * opened bare (it takes the profile when the world adopts it), and a bare
 * handle has no maps table id, so no edited square was ever re-read. */
static int
client_diff_squares(
    const struct DiskSnap* old_snap,
    const struct DiskSnap* new_snap,
    const struct ClientDiff* diff,
    int table_id,
    int** out_xs,
    int** out_zs)
{
    const struct ClientIndexDiff* maps = NULL;
    const struct TableSnap* tables[2];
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
    tables[0] = &old_snap->tables[table_id];
    tables[1] = &new_snap->tables[table_id];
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

            if( !snap_has(tables[t], id) )
                continue;
            name = tables[t]->ident[id];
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

/* ------------------------------------------------------------------ */
/* Naming what a restart-only kind changed                             */
/* ------------------------------------------------------------------ */

/* A config kind's name as the content spells it, and the namespace its
 * records are named in (-1: none the server keeps). */
static const char*
kind_name(
    int kind,
    int* out_pack)
{
    static const struct
    {
        int kind;
        const char* name;
        int pack;
    } k_kinds[] = {
        { RSCACHE_DAT2_CONFIG_KIND_UNDERLAY, "underlay", -1 },
        { RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, "idk", TORIRSSERVER_PACK_IDK },
        { RSCACHE_DAT2_CONFIG_KIND_OVERLAY, "overlay", -1 },
        { RSCACHE_DAT2_CONFIG_KIND_INV, "inv", TORIRSSERVER_PACK_INV },
        { RSCACHE_DAT2_CONFIG_KIND_LOCS, "loc", TORIRSSERVER_PACK_LOC },
        { RSCACHE_DAT2_CONFIG_KIND_ENUM, "enum", TORIRSSERVER_PACK_ENUM },
        { RSCACHE_DAT2_CONFIG_KIND_NPC, "npc", TORIRSSERVER_PACK_NPC },
        { RSCACHE_DAT2_CONFIG_KIND_OBJECT, "obj", TORIRSSERVER_PACK_OBJ },
        { RSCACHE_DAT2_CONFIG_KIND_PARAMS, "param", TORIRSSERVER_PACK_PARAM },
        { RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, "seq", TORIRSSERVER_PACK_SEQ },
        { RSCACHE_DAT2_CONFIG_KIND_SPOTANIM, "spotanim", TORIRSSERVER_PACK_SPOTANIM },
        { RSCACHE_DAT2_CONFIG_KIND_VARBIT, "varbit", TORIRSSERVER_PACK_VARBIT },
        { RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, "varp", TORIRSSERVER_PACK_VARP },
        { RSCACHE_DAT2_CONFIG_KIND_VARCLIENT, "varc", -1 },
        { RSCACHE_DAT2_CONFIG_KIND_HITSPLAT, "hitsplat", TORIRSSERVER_PACK_HITSPLAT },
        { RSCACHE_DAT2_CONFIG_KIND_HEALTHBAR, "healthbar", TORIRSSERVER_PACK_HEALTHBAR },
        { RSCACHE_DAT2_CONFIG_KIND_STRUCT, "struct", TORIRSSERVER_PACK_STRUCT },
        { RSCACHE_DAT2_CONFIG_KIND_AREA, "mapelement", -1 },
        { RSCACHE_DAT2_CONFIG_KIND_DBROW, "dbrow", TORIRSSERVER_PACK_DBROW },
        { RSCACHE_DAT2_CONFIG_KIND_DBTABLE, "dbtable", TORIRSSERVER_PACK_DBTABLE },
    };

    *out_pack = -1;
    for( size_t i = 0; i < sizeof(k_kinds) / sizeof(k_kinds[0]); i++ )
        if( k_kinds[i].kind == kind )
        {
            *out_pack = k_kinds[i].pack;
            return k_kinds[i].name;
        }
    return NULL;
}

/* One record of `kind` into `out` at `*at`: its name, else `#<id>`. */
static void
records_put(
    char* out,
    size_t size,
    size_t* at,
    int pack,
    uint32_t id,
    const char* how)
{
    const char* name = NULL;

    if( *at >= size )
        return;
    if( id == 0x00FFFFFFu )
        name = "[default]";
    else if( pack >= 0 )
        name = ToriRSServer_ContentSymbolName((enum ToriRSServerPackKind)pack, (int)id);
    if( name )
        *at += (size_t)snprintf(out + *at, size - *at, "%s%s%s", *at ? ", " : "", name, how);
    else
        *at += (size_t)snprintf(out + *at, size - *at, "%s#%u%s", *at ? ", " : "", (unsigned)id, how);
}

/*
 * The records of config kind `kind` that differ between the running pair's
 * server cache and the rebuilt one, named ("enum_3504", "varp quest_x (new)",
 * "#4012 (removed)"), at most three and then a count, into `out`. Both disks
 * are the worker's own: the running pair is opened again from its folder (a
 * pair folder is never written once published), never through the running
 * world's handle (the locking rule). 0 when a group does not load.
 */
static int
kind_records_changed(
    struct RSCache_Dat2Disk* running,
    struct RSCache_Dat2Disk* rebuilt,
    int kind,
    int pack,
    char* out,
    size_t size)
{
    struct TorirsPack_GroupFiles a;
    struct TorirsPack_GroupFiles b;
    int ia = 0;
    int ib = 0;
    int named = 0;
    int more = 0;
    size_t at = 0;

    out[0] = '\0';
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    if( !TorirsPack_GroupFilesLoad(running, TORIRSSERVER_SERVCACHE_CONFIG_INDEX, kind, &a) )
        return 0;
    if( !TorirsPack_GroupFilesLoad(rebuilt, TORIRSSERVER_SERVCACHE_CONFIG_INDEX, kind, &b) )
    {
        TorirsPack_GroupFilesFree(&a);
        return 0;
    }
    while( ia < a.count || ib < b.count )
    {
        uint32_t id;
        const char* how = NULL;

        if( ib >= b.count || (ia < a.count && a.ids[ia] < b.ids[ib]) )
        {
            id = a.ids[ia++];
            how = " (removed)";
        }
        else if( ia >= a.count || b.ids[ib] < a.ids[ia] )
        {
            id = b.ids[ib++];
            how = " (new)";
        }
        else
        {
            id = a.ids[ia];
            if( a.sizes[ia] != b.sizes[ib] || memcmp(a.data[ia], b.data[ib], a.sizes[ia]) != 0 )
                how = "";
            ia++;
            ib++;
        }
        if( !how )
            continue;
        if( named < 3 )
        {
            records_put(out, size, &at, pack, id, how);
            named++;
        }
        else
            more++;
    }
    if( more > 0 && at < size )
        snprintf(out + at, size - at, " and %d more", more);
    TorirsPack_GroupFilesFree(&a);
    TorirsPack_GroupFilesFree(&b);
    return 1;
}

/*
 * The records of `kind` the rebuilt pair adds that the boot's name tables do
 * not name, listed into `out` (at most three, then a count): a script compiled
 * against such a name holds its id, and the running world finds no symbol for
 * it until a restart. The count, or -1 when a group does not load.
 */
static int
kind_new_records_unnamed(
    struct RSCache_Dat2Disk* running,
    struct RSCache_Dat2Disk* rebuilt,
    int kind,
    int pack,
    char* out,
    size_t size)
{
    struct TorirsPack_GroupFiles a;
    struct TorirsPack_GroupFiles b;
    int found = 0;
    size_t at = 0;

    out[0] = '\0';
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    if( !TorirsPack_GroupFilesLoad(running, TORIRSSERVER_SERVCACHE_CONFIG_INDEX, kind, &a) )
        return -1;
    if( !TorirsPack_GroupFilesLoad(rebuilt, TORIRSSERVER_SERVCACHE_CONFIG_INDEX, kind, &b) )
    {
        TorirsPack_GroupFilesFree(&a);
        return -1;
    }
    for( int i = 0; i < b.count; i++ )
    {
        if( b.ids[i] == 0x00FFFFFFu || TorirsPack_GroupFilesFind(&a, b.ids[i]) >= 0 )
            continue;
        if( ToriRSServer_ContentSymbolName((enum ToriRSServerPackKind)pack, (int)b.ids[i]) )
            continue;
        if( found++ < 3 )
            records_put(out, size, &at, -1, b.ids[i], " (new)");
    }
    if( found > 3 && at < size )
        snprintf(out + at, size - at, " and %d more", found - 3);
    TorirsPack_GroupFilesFree(&a);
    TorirsPack_GroupFilesFree(&b);
    return found;
}

/* ------------------------------------------------------------------ */
/* The job                                                             */
/* ------------------------------------------------------------------ */

/* Everything a reload prepares before it applies anything. */
struct ServCacheReloadPlan
{
    struct ToriRSServerCache* cache;
    /** What the rebuilt pair changed against the running one (reload_plan
     *  reads nothing else to find out). */
    struct DevStore_Delta delta;
    /** The rebuilt server cache's reference tables (the stand-in's). */
    struct DiskSnap snap;
    struct RSCache_ServerPack pack;
    int pack_open;
    int kinds[TORIRSSERVER_SERVCACHE_KINDS];
    int kind_count;
    struct SSVM_Provider* shadow;
    int scripts_changed;
    int scripts_differ;
    /** The mapspawns groups changed: staged at the tick (the locking rule). */
    int spawns_differ;
    struct ToriRSServerSpawnsStaged* spawns;
    int client_changed;
    /** The rebuilt pair's client cache is another folder than the running
     *  one's: the world's handle and the JS5 store move to it even when its
     *  master index is the same, so nothing holds the old folder open. */
    int client_moved;
    struct ClientDiff client;
    /** The JS5 store of the rebuilt client cache, opened off the tick (NULL:
     *  switched at the tick, as before). */
    struct Js5ServerCache* js5;
    /** The squares the changed maps archives hold (heap, ServerWorld). */
    int square_count;
    int* xs;
    int* zs;
};

static void
plan_free(struct ServCacheReloadPlan* plan)
{
    if( plan->pack_open )
        ToriRSServer_ServPackCloseCache(&plan->pack);
    ToriRSServer_ScriptsReloadDiscard(plan->shadow);
    ToriRSServer_ContentSpawnsStagedFree(plan->spawns);
    client_diff_free(&plan->client);
    DevStore_DeltaFree(&plan->delta);
    ToriRSServer_SessionJs5Discard(plan->js5);
    ToriMem_Free(ToriMem_ServerWorld(), plan->xs);
    ToriMem_Free(ToriMem_ServerWorld(), plan->zs);
    snap_free(&plan->snap);
    if( plan->cache )
    {
        ToriRSServer_ServCacheClose(plan->cache);
        ToriMem_Free(ToriMem_ServerContent(), plan->cache);
    }
    memset(plan, 0, sizeof(*plan));
}

struct ToriRSServerReloadJob
{
    struct ToriRSServer* srv;

    /* Copied by the tick before the worker starts; the worker's to read. */
    char dir[TORIRSSERVER_RELOAD_PATH_MAX];
    char client_dir[TORIRSSERVER_RELOAD_PATH_MAX];
    char content_dir[1100];
    char running_dir[TORIRSSERVER_RELOAD_PATH_MAX];
    char running_client_dir[1100];
    struct TorirsPack_Names running_names;
    uint32_t running_master_crc;
    uint32_t running_wide;
    /** The running server cache's generation (0: a packed cache). */
    uint32_t running_generation;
    int maps_table;
    int scripts_ok;
    struct DiskSnap running_snap;
    /** Present when the world holds a client cache handle. */
    int world_present;
    struct DiskSnap world_snap;

    /* What the job prepared against, checked again before it applies. */
    struct ToriRSServerCache* running;
    struct RSCache_Dat2Disk* world_cache;
    struct SSVM_Provider* scripts;

    /* The worker's until `done`, then the tick's. */
    struct ServCacheReloadPlan plan;
    struct ToriRSServerReloadResult result;
    int prepared;
    long lock;
    long client_lock;
    double lock_ms;
    double prepare_ms;
    /** Where the preparation went: opening the rebuilt pair, its checks,
     *  the freshness of its inputs, taking the delta, the plan without the
     *  scripts, the scripts' shadow table. */
    double phase_ms[6];
    /** Where the tick's apply went: staging the spawns, the JS5 store, the
     *  config kinds, the scripts' swap, the spawns, the client half. */
    double apply_ms[6];

    /* The tick's. */
    double begin_ms;
    double snapshot_ms;
    double last_poll_ms;
    double longest_tick_ms;
    int threaded;

    /** The hand-off (the locking rule). */
    int done;
};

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

/* ------------------------------------------------------------------ */
/* The delta: what a reload applies                                    */
/* ------------------------------------------------------------------ */

/* The reload applies a DELTA (src/devstore/devstore.h, struct DevStore_Delta):
 * the groups of each half that changed, and what they mean (config records by
 * type, scripts by id, squares, spawn squares, restart sentences). The plan
 * (reload_plan) is made from the delta alone: no cache is diffed to find what
 * changed. */

static void
delta_group_push(
    struct DevStore_DeltaGroup** groups,
    int* count,
    int* cap,
    int index,
    int group,
    char change)
{
    if( *count == *cap )
    {
        *cap = *cap ? *cap * 2 : 64;
        *groups = ToriMem_Realloc(ToriMem_ServerContent(), *groups, (size_t)*cap * sizeof(**groups));
        assert(*groups);
    }
    (*groups)[*count].index = index;
    (*groups)[*count].group = group;
    (*groups)[*count].change = change;
    (*count)++;
}

/* Every group of two copies of a cache's reference tables that differs, in
 * (index, group) order: what a delta's group lists say. */
static void
delta_groups_diff(
    const struct DiskSnap* old_snap,
    const struct DiskSnap* new_snap,
    struct DevStore_DeltaGroup** out,
    int* out_count)
{
    int cap = 0;

    *out = NULL;
    *out_count = 0;
    for( int index = 0; index < RSCACHE_DAT2_DISK_TABLE_CAPACITY; index++ )
    {
        const struct TableSnap* a = &old_snap->tables[index];
        const struct TableSnap* b = &new_snap->tables[index];
        int count = a->archive_count > b->archive_count ? a->archive_count : b->archive_count;

        if( !a->present && !b->present )
            continue;
        for( int id = 0; id < count; id++ )
        {
            int in_a = snap_has(a, id);
            int in_b = snap_has(b, id);

            if( archive_same(a, b, id) )
                continue;
            delta_group_push(out, out_count, &cap, index, id,
                             !in_a ? DEVSTORE_ADDED : !in_b ? DEVSTORE_REMOVED : DEVSTORE_CHANGED);
        }
    }
}

/*
 * STAND-IN until the development store publishes a delta with each
 * generation: the delta of the rebuilt pair against the running one, from the
 * two caches' reference tables (the running world's copies the tick took, the
 * rebuilt disks the worker owns). Lists groups only -- client and server --
 * and the squares the changed map groups hold; reload_plan finds the meaning
 * of the server groups by their index (config kinds, the scripts index,
 * named groups). 0 when the rebuilt client cache does not open.
 */
static int
reload_delta_standin(
    struct ToriRSServerReloadJob* job,
    struct ToriRSServerCache* cache,
    struct DevStore_Delta* delta)
{
    struct ServCacheReloadPlan* plan = &job->plan;
    int client_changed = cache->stamp.master_crc != job->running_master_crc;
    int client_moved = strcmp(cache->client_dir, job->running_client_dir) != 0;

    memset(delta, 0, sizeof(*delta));
    snap_take(cache->disk, &plan->snap);
    delta_groups_diff(&job->running_snap, &plan->snap, &delta->server_groups, &delta->server_group_count);
    /* The groups of the scripts index are the scripts, by id. */
    {
        int scripts = cache->has_scripts ? scripts_index(cache) : -1;

        for( int i = 0; i < delta->server_group_count && scripts >= 0; i++ )
        {
            if( delta->server_groups[i].index != scripts )
                continue;
            delta->scripts = ToriMem_Realloc(
                ToriMem_ServerContent(), delta->scripts, (size_t)(delta->script_count + 1) * sizeof(*delta->scripts));
            assert(delta->scripts);
            delta->scripts[delta->script_count].id = delta->server_groups[i].group;
            delta->scripts[delta->script_count].change = delta->server_groups[i].change;
            delta->scripts[delta->script_count].name = NULL;
            delta->script_count++;
        }
    }
    if( client_changed || client_moved )
    {
        struct DiskSnap rebuilt_client;
        struct DiskSnap none;

        if( !ToriRSServer_ServCacheOpenClient(cache) )
            return 0;
        if( client_changed )
        {
            struct ClientDiff diff;
            int* xs = NULL;
            int* zs = NULL;
            int count;

            memset(&none, 0, sizeof(none));
            snap_take(cache->client_disk, &rebuilt_client);
            delta_groups_diff(job->world_present ? &job->world_snap : &none, &rebuilt_client,
                              &delta->client_groups, &delta->client_group_count);
            client_diff(job->world_present ? &job->world_snap : &none, &rebuilt_client, &diff);
            count = client_diff_squares(job->world_present ? &job->world_snap : &none, &rebuilt_client,
                                        &diff, job->maps_table, &xs, &zs);
            if( count > 0 )
            {
                delta->squares = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)count, sizeof(*delta->squares));
                assert(delta->squares);
                for( int i = 0; i < count; i++ )
                {
                    delta->squares[i].x = xs[i];
                    delta->squares[i].z = zs[i];
                }
                delta->square_count = count;
            }
            ToriMem_Free(ToriMem_ServerWorld(), xs);
            ToriMem_Free(ToriMem_ServerWorld(), zs);
            client_diff_free(&diff);
            snap_free(&rebuilt_client);
        }
    }
    return 1;
}

/* Whether the delta lists server group (`index`, `group`). */
static int
delta_has_server_group(
    const struct DevStore_Delta* delta,
    int index,
    int group)
{
    int lo = 0;
    int hi = delta->server_group_count - 1;

    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;
        const struct DevStore_DeltaGroup* g = &delta->server_groups[mid];
        int c = g->index != index ? (g->index < index ? -1 : 1) : (g->group < group ? -1 : g->group > group);

        if( c == 0 )
            return 1;
        if( c < 0 )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

/* Whether the delta lists the server cache's group named `name` (found in
 * the rebuilt cache's tables, or the running one's when it was removed). */
static int
delta_has_named(
    const struct ToriRSServerReloadJob* job,
    struct ToriRSServerCache* cache,
    const struct DevStore_Delta* delta,
    const char* name)
{
    int index = 0;
    int group = 0;

    if( TorirsPack_FindNamedGroup(cache->disk, name, &index, &group) )
        return delta_has_server_group(delta, index, group);
    if( snap_find_named(&job->running_snap, name, &index, &group) )
        return delta_has_server_group(delta, index, group);
    return 0;
}

/* The config kinds the delta touches, ascending: its server records' types
 * and its server groups of the config index. */
static int
delta_kinds(
    const struct DevStore_Delta* delta,
    int* kinds)
{
    uint8_t seen[TORIRSSERVER_SERVCACHE_KINDS];
    int count = 0;

    memset(seen, 0, sizeof(seen));
    for( int i = 0; i < delta->server_record_count; i++ )
        if( delta->server_records[i].type >= 0 && delta->server_records[i].type < TORIRSSERVER_SERVCACHE_KINDS )
            seen[delta->server_records[i].type] = 1;
    for( int i = 0; i < delta->server_group_count; i++ )
        if( delta->server_groups[i].index == TORIRSSERVER_SERVCACHE_CONFIG_INDEX &&
            delta->server_groups[i].group >= 0 && delta->server_groups[i].group < TORIRSSERVER_SERVCACHE_KINDS )
            seen[delta->server_groups[i].group] = 1;
    for( int k = 0; k < TORIRSSERVER_SERVCACHE_KINDS; k++ )
        if( seen[k] )
            kinds[count++] = k;
    return count;
}

/* The delta's records of `kind`, named, at most three then a count; `added`
 * only the added ones whose name the boot's tables lack (a script compiled
 * against such a name holds an id the running world finds no symbol for).
 * The number listed. */
static int
delta_kind_records(
    const struct DevStore_Delta* delta,
    int kind,
    int pack,
    int added_unnamed,
    char* out,
    size_t size)
{
    size_t at = 0;
    int found = 0;

    out[0] = '\0';
    for( int i = 0; i < delta->server_record_count; i++ )
    {
        const struct DevStore_DeltaRecord* r = &delta->server_records[i];
        const char* how = r->change == DEVSTORE_ADDED ? " (new)" : r->change == DEVSTORE_REMOVED ? " (removed)" : "";

        if( r->type != kind )
            continue;
        if( added_unnamed )
        {
            if( r->change != DEVSTORE_ADDED || (uint32_t)r->id == 0x00FFFFFFu || pack < 0 )
                continue;
            if( r->name ? ToriRSServer_ContentSymbol((enum ToriRSServerPackKind)pack, r->name) >= 0
                        : ToriRSServer_ContentSymbolName((enum ToriRSServerPackKind)pack, r->id) != NULL )
                continue;
        }
        if( found++ < 3 )
        {
            if( r->name && at < size )
                at += (size_t)snprintf(out + at, size - at, "%s%s%s", at ? ", " : "", r->name, how);
            else
                records_put(out, size, &at, pack, (uint32_t)r->id, how);
        }
    }
    if( found > 3 && at < size )
        snprintf(out + at, size - at, " and %d more", found - 3);
    return found;
}

/* Steps 3-4 from the delta: what restarts, then every change prepared. 1
 * with the plan ready to apply (or holding nothing to apply), 0 after the
 * result says why (FAILED or RESTART_NEEDED). */
static int
reload_plan(
    struct ToriRSServerReloadJob* job,
    struct ToriRSServerCache* cache)
{
    struct ServCacheReloadPlan* plan = &job->plan;
    struct ToriRSServerReloadResult* result = &job->result;
    const struct DevStore_Delta* delta = &plan->delta;
    char why[TORIRSSERVER_RELOAD_LINE_MAX];
    int kinds[TORIRSSERVER_SERVCACHE_KINDS];
    int kind_count;
    int restart = 0;

    /* What the running world reads at boot only. */
    for( int i = 0; i < delta->restart_count; i++ )
    {
        ToriRSServer_ReloadRestart(result, "%s", delta->restart[i]);
        restart = 1;
    }
    if( delta_has_named(job, cache, delta, TORIRSPACK_GROUP_FIELDS) )
    {
        ToriRSServer_ReloadRestart(result, "the field registers (`fields`) changed: the band "
                                           "bindings are made at boot");
        restart = 1;
    }
    if( delta_has_named(job, cache, delta, "category") )
    {
        ToriRSServer_ReloadRestart(result, "the `category` name table changed: read at boot with "
                                           "the content symbols");
        restart = 1;
    }
    if( delta_has_named(job, cache, delta, "stat") )
    {
        ToriRSServer_ReloadRestart(result, "the `stat` name table changed: read at boot with the "
                                           "content symbols");
        restart = 1;
    }
    kind_count = delta_kinds(delta, kinds);
    {
        struct ToriRSServerCache* old = NULL;

        for( int k = 0; k < kind_count; k++ )
        {
            int kind = kinds[k];
            char records[160];
            const char* name;
            int pack;
            int live;

            name = kind_name(kind, &pack);
            live = ToriRSServer_ReloadConfigKindLive(kind, why, sizeof(why));
            /* Live unless the change only a restart can take is in it: a
             * NEW enum or param name (the boot's name tables lack it). */
            if( live && kind != RSCACHE_DAT2_CONFIG_KIND_ENUM && kind != RSCACHE_DAT2_CONFIG_KIND_PARAMS )
            {
                plan->kinds[plan->kind_count++] = kind;
                continue;
            }
            records[0] = '\0';
            /* A delta that names records says which; one that names only the
             * group (the stand-in) is answered from the running pair's own
             * folder, opened again (a published folder never changes). */
            if( delta->server_record_count == 0 && !old && strcmp(job->running_dir, cache->dir) != 0 )
            {
                old = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*old));
                assert(old);
                if( !ToriRSServer_ServCacheOpen(old, job->running_dir) )
                {
                    ToriRSServer_ServCacheClose(old);
                    ToriMem_Free(ToriMem_ServerContent(), old);
                    old = NULL;
                }
            }
            if( live )
            {
                int unnamed = delta->server_record_count > 0
                                  ? delta_kind_records(delta, kind, pack, 1, records, sizeof(records))
                              : old ? kind_new_records_unnamed(old->disk, cache->disk, kind, pack, records,
                                                               sizeof(records))
                                    : -1;

                if( unnamed == 0 )
                {
                    plan->kinds[plan->kind_count++] = kind;
                    continue;
                }
                if( unnamed > 0 )
                    ToriRSServer_ReloadRestart(result, "config %s %s: a new %s's name is read at "
                                               "boot with the content symbols",
                                               name, records, name);
                else
                    ToriRSServer_ReloadRestart(result, "config %s changed and the running pair's "
                                               "own folder cannot be compared with it: a new %s "
                                               "name may be in it",
                                               name, name);
                restart = 1;
                continue;
            }
            if( delta->server_record_count > 0 )
                delta_kind_records(delta, kind, pack, 0, records, sizeof(records));
            else if( old )
                kind_records_changed(old->disk, cache->disk, kind, pack, records, sizeof(records));
            if( name && records[0] )
                ToriRSServer_ReloadRestart(result, "config %s %s changed: %s", name, records, why);
            else if( name )
                ToriRSServer_ReloadRestart(result, "config %s changed: %s", name, why);
            else
                ToriRSServer_ReloadRestart(result, "config kind %d changed: %s", kind, why);
            restart = 1;
        }
        if( old )
        {
            ToriRSServer_ServCacheClose(old);
            ToriMem_Free(ToriMem_ServerContent(), old);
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
     * pair's until this reload swaps them. The groups to invalidate and the
     * squares to re-read are the delta's. */
    plan->client_changed = delta->client_group_count > 0;
    plan->client_moved = strcmp(cache->client_dir, job->running_client_dir) != 0;
    if( (plan->client_changed || plan->client_moved) && !cache->client_disk &&
        !ToriRSServer_ServCacheOpenClient(cache) )
    {
        refuse(result, "the rebuilt client cache %s does not open", cache->client_dir);
        return 0;
    }
    for( int i = 0; i < delta->client_group_count; i++ )
    {
        const struct DevStore_DeltaGroup* g = &delta->client_groups[i];
        struct ClientIndexDiff* d = plan->client.index_count > 0
                                        ? &plan->client.indexes[plan->client.index_count - 1]
                                        : NULL;

        if( !d || d->index != g->index )
        {
            int n = 0;

            /* The groups of one index are consecutive (the list is sorted). */
            while( i + n < delta->client_group_count && delta->client_groups[i + n].index == g->index )
                n++;
            assert(plan->client.index_count < RSCACHE_DAT2_DISK_TABLE_CAPACITY);
            d = &plan->client.indexes[plan->client.index_count++];
            d->index = g->index;
            d->archives = ToriMem_Alloc(ToriMem_ServerNet(), (size_t)n * sizeof(int));
            assert(d->archives);
        }
        d->archives[d->count++] = g->group;
        plan->client.archive_total++;
    }
    if( delta->square_count > 0 )
    {
        plan->xs = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)delta->square_count * sizeof(int));
        plan->zs = ToriMem_Alloc(ToriMem_ServerWorld(), (size_t)delta->square_count * sizeof(int));
        assert(plan->xs);
        assert(plan->zs);
        for( int i = 0; i < delta->square_count; i++ )
        {
            plan->xs[i] = delta->squares[i].x;
            plan->zs[i] = delta->squares[i].z;
        }
        plan->square_count = delta->square_count;
    }

    /* The JS5 store the clients will be served from, opened here rather
     * than at the tick (its master is built over every reference table). */
    if( plan->client_moved )
        plan->js5 = ToriRSServer_SessionJs5Prepare(cache->client_dir);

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

    /* The scripts: the delta's script list, or a group of the scripts index
     * or the `scripts` group itself (the stand-in lists groups only). */
    {
        int scripts = cache->has_scripts ? scripts_index(cache) : -1;

        plan->scripts_differ = delta->script_count > 0 ||
                               (cache->has_scripts && delta_has_named(job, cache, delta, TORIRSPACK_GROUP_SCRIPTS));
        for( int i = 0; i < delta->server_group_count && !plan->scripts_differ && scripts >= 0; i++ )
            plan->scripts_differ = delta->server_groups[i].index == scripts;
    }
    /* No table ran when the job started: nothing to compare against (the
     * first ToriRSServer_ScriptsLoad reads the running cache, which this
     * reload makes the rebuilt one), unless a login loads one meanwhile --
     * then the tick prepares the shadow (reload_apply). */
    if( plan->scripts_differ && job->scripts_ok )
    {
        double t = reload_now_ms();
        int ok;

        /* A delta that lists its scripts: only those are read; the stand-in
         * lists groups only, and the whole table is read. */
        if( delta->script_count > 0 )
        {
            int32_t* ids = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)delta->script_count * sizeof(*ids));
            char* removed = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)delta->script_count);

            assert(ids);
            assert(removed);
            for( int i = 0; i < delta->script_count; i++ )
            {
                ids[i] = delta->scripts[i].id;
                removed[i] = delta->scripts[i].change == DEVSTORE_REMOVED;
            }
            ok = ToriRSServer_ScriptsReloadPrepareDelta(job->srv, cache, ids, removed, delta->script_count,
                                                        &plan->shadow, &plan->scripts_changed, why, sizeof(why));
            ToriMem_Free(ToriMem_ServerContent(), ids);
            ToriMem_Free(ToriMem_ServerContent(), removed);
        }
        else
            ok = ToriRSServer_ScriptsReloadPrepare(job->srv, cache, &plan->shadow, &plan->scripts_changed, why,
                                                   sizeof(why));

        job->phase_ms[5] = reload_now_ms() - t;
        if( !ok )
        {
            refuse(result, "scripts: %s", why);
            return 0;
        }
    }

    plan->spawns_differ = delta->spawn_square_count > 0 ||
                          delta_has_named(job, cache, delta, TORIRS_MAPSPAWNS_GROUP) ||
                          delta_has_named(job, cache, delta, TORIRS_MAPSPAWNS_GROUP_SQUARES);
    return 1;
}

/*
 * THE ONE PLACE a reload's path is decided. A world that booted on a
 * development store's generation (a map-editor session) moves only to the
 * same or a later generation of the same store, by the deltas between them:
 * the store built it from the content the running one was built from plus
 * the changes its deltas list, and its verifier checks that, so what a packed
 * pair has to prove about itself here (its layout against the pack revconfig
 * as it is now, its inputs against the tree) it does not. A world that booted
 * on a packed pair (no store) is re-read by diffing the two pairs. Anything
 * else is the editor server's bug, and asserts: a session never diffs.
 */
enum reload_path
{
    RELOAD_BY_DELTA,
    RELOAD_BY_DIFF,
};

static enum reload_path
reload_path_choose(
    const struct ToriRSServerReloadJob* job,
    const struct ToriRSServerCache* cache,
    char* session,
    char* running,
    size_t size)
{
    if( job->running_generation && cache->generation )
    {
        int const same_store = ToriRSServer_StoreSessionOf(job->dir, session, size)
                               && ToriRSServer_StoreSessionOf(job->running_dir, running, size)
                               && strcmp(session, running) == 0;
        assert(same_store);
        assert(cache->generation >= job->running_generation);
        return RELOAD_BY_DELTA;
    }
    /* One booted on a generation never reloads a packed pair, nor the
     * reverse. */
    assert(!job->running_generation);
    assert(!cache->generation);
    return RELOAD_BY_DIFF;
}

/* Steps 2-4, on the worker: check the rebuilt pair, take what changed (its
 * delta), and prepare every change. 1 with the plan ready to apply (or
 * holding nothing to apply), 0 after the result says why (FAILED or
 * RESTART_NEEDED). */
static int
reload_prepare(struct ToriRSServerReloadJob* job)
{
    struct ServCacheReloadPlan* plan = &job->plan;
    struct ToriRSServerReloadResult* result = &job->result;
    const char* dir = job->dir;
    const char* client_dir = job->client_dir;
    struct ToriRSServerCache* cache;
    char session[TORIRSSERVER_RELOAD_PATH_MAX];
    char running[TORIRSSERVER_RELOAD_PATH_MAX];
    int following;
    double t = reload_now_ms();

    cache = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*cache));
    assert(cache);
    plan->cache = cache;
    if( !ToriRSServer_ServCacheOpen(cache, dir) )
    {
        refuse(result, "the server cache %s does not open (see the server log)", dir);
        return 0;
    }
    job->phase_ms[0] = reload_now_ms() - t;
    t = reload_now_ms();
    following = reload_path_choose(job, cache, session, running, sizeof(session)) == RELOAD_BY_DELTA;
    if( following )
        ToriRSServer_ReloadLine(result, "reload: by delta, generation %u -> %u of the store in %s",
                                (unsigned)job->running_generation, (unsigned)cache->generation, session);
    else
        ToriRSServer_ReloadLine(result, "reload: a packed pair, by diff against the running one (no development "
                                        "store)");
    /* A store publishes a generation's two halves together, from one build:
     * they are each other's pair by construction, and the stamp check (the
     * client cache opened, its master index computed) is a packed pair's. */
    if( following )
        snprintf(cache->client_dir, sizeof(cache->client_dir), "%s", client_dir);
    else if( !ToriRSServer_ServCacheStampCheck(cache, client_dir, "RELOAD REFUSED") )
    {
        refuse(result,
               "the server cache %s is not the client cache %s's pair (stamp; see the server "
               "log): rebuild both with one `torirspack build`",
               dir, client_dir);
        return 0;
    }
    {
        uint32_t wide = 0;

        if( !ToriRSServer_ServCacheWide(cache, "RELOAD REFUSED", &wide) )
        {
            refuse(result, "the server cache %s's wide-id set does not read (see the server log)",
                   dir);
            return 0;
        }
        /* Every client's codecs and the wire follow the set: a change is a
         * new world, not a reload. */
        if( wide != job->running_wide )
        {
            refuse(result,
                   "the server cache %s was built with another [ids] wide set than the running "
                   "world's: restart",
                   dir);
            return 0;
        }
    }
    if( !following && !ToriRSServer_RevconfigLayoutCheckNow(cache->stamp.layout_hash, dir, "RELOAD REFUSED") )
    {
        refuse(result,
               "the rebuilt server cache %s was not built from the pack revconfig the server "
               "revconfig names (see the server log)",
               dir);
        return 0;
    }
    if( strcmp(job->running_names.rev, cache->names.rev) != 0 )
    {
        refuse(result,
               "the rebuilt cache's records use the name tables of `%s`; the running world's "
               "`%s`. Another revision's names are a restart, not a reload",
               cache->names.rev[0] ? cache->names.rev : "(the tree's)",
               job->running_names.rev[0] ? job->running_names.rev : "(the tree's)");
        return 0;
    }
    job->phase_ms[1] = reload_now_ms() - t;
    t = reload_now_ms();
    /* A generation of the store the running one came from, after it: its
     * deltas say what changed, and its number is its freshness stamp. */
    if( following )
    {
        char why[TORIRSSERVER_RELOAD_LINE_MAX];

        ToriRSServer_ReloadLine(result, "freshness: generation %u, as published (the store's verifier checks it)",
                                (unsigned)cache->generation);
        job->phase_ms[2] = reload_now_ms() - t;
        t = reload_now_ms();
        if( !ToriRSServer_StoreDeltaBetween(session, job->running_generation, cache->generation, &plan->delta, why,
                                 sizeof(why)) )
        {
            refuse(result, "the delta from generation %u to %u does not read: %s", (unsigned)job->running_generation,
                   (unsigned)cache->generation, why);
            return 0;
        }
        ToriRSServer_ReloadLine(result,
                                "delta: generations %u..%u: %d client group(s), %d server group(s), %d server "
                                "record(s), %d script(s), %d square(s), %d spawn square(s)%s",
                                (unsigned)job->running_generation + 1, (unsigned)cache->generation,
                                plan->delta.client_group_count, plan->delta.server_group_count,
                                plan->delta.server_record_count, plan->delta.script_count, plan->delta.square_count,
                                plan->delta.spawn_square_count, plan->delta.restart_count ? ", and a restart" : "");
        job->phase_ms[3] = reload_now_ms() - t;
        t = reload_now_ms();
        {
            int ok = reload_plan(job, cache);
            job->phase_ms[4] = reload_now_ms() - t - job->phase_ms[5];
            return ok;
        }
    }
    {
        int stale = ToriRSServer_ServCacheInputsCheck(cache, job->content_dir);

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
    /* What changed: the generation's delta. Nothing below reads a cache to
     * find out. */
    job->phase_ms[2] = reload_now_ms() - t;
    t = reload_now_ms();
    if( !reload_delta_standin(job, cache, &plan->delta) )
    {
        refuse(result, "the client cache %s of the rebuilt pair does not open", cache->client_dir);
        return 0;
    }
    job->phase_ms[3] = reload_now_ms() - t;
    t = reload_now_ms();
    {
        int ok = reload_plan(job, cache);
        job->phase_ms[4] = reload_now_ms() - t - job->phase_ms[5];
        return ok;
    }
}

/* Step 1 and the rest, on the worker (or the caller's thread when there is
 * none). */
static void
reload_job_prepare(struct ToriRSServerReloadJob* job)
{
    int wait_ms = reload_lock_wait_ms();
    int timed_out = 0;
    double t0 = reload_now_ms();
    double t1;

    job->lock = ToriRSServer_PackLockSharedWithin(job->dir, wait_ms, &timed_out);
    if( timed_out )
    {
        refuse(&job->result, "a build held %s for more than %d ms; try the reload again", job->dir,
               wait_ms);
        job->lock_ms = reload_now_ms() - t0;
        return;
    }
    job->client_lock = ToriRSServer_PackLockSharedWithin(job->client_dir, wait_ms, &timed_out);
    if( timed_out )
    {
        refuse(&job->result, "a build held %s for more than %d ms; try the reload again",
               job->client_dir, wait_ms);
        job->lock_ms = reload_now_ms() - t0;
        return;
    }
    t1 = reload_now_ms();
    job->lock_ms = t1 - t0;
    job->prepared = reload_prepare(job);
    job->prepare_ms = reload_now_ms() - t1;
}

#if defined(_WIN32)
static DWORD WINAPI
reload_worker_main(LPVOID arg)
#elif !defined(__EMSCRIPTEN__)
static void*
reload_worker_main(void* arg)
#endif
#if defined(_WIN32) || !defined(__EMSCRIPTEN__)
{
    struct ToriRSServerReloadJob* job = (struct ToriRSServerReloadJob*)arg;

    reload_job_prepare(job);
    /* The worker's last access to the job: from here it is the tick's. */
    __atomic_store_n(&job->done, 1, __ATOMIC_RELEASE);
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}
#endif

/* A detached worker for `job`; 0 when the platform has none to give. */
static int
reload_thread_start(struct ToriRSServerReloadJob* job)
{
#if defined(_WIN32)
    HANDLE thread = CreateThread(NULL, RELOAD_WORKER_STACK, reload_worker_main, job,
                                 STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);

    if( !thread )
        return 0;
    CloseHandle(thread);
    return 1;
#elif defined(__EMSCRIPTEN__)
    (void)job;
    return 0;
#else
    pthread_t thread;
    pthread_attr_t attr;
    int rc;

    if( pthread_attr_init(&attr) != 0 )
        return 0;
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, RELOAD_WORKER_STACK);
    rc = pthread_create(&thread, &attr, reload_worker_main, job);
    pthread_attr_destroy(&attr);
    return rc == 0;
#endif
}

/* On the tick: the request's folders, the copies of the running world the
 * worker reads, then the worker. A refusal that needs no preparing is a job
 * already done. */
static struct ToriRSServerReloadJob*
reload_job_begin(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request,
    int threaded)
{
    struct ToriRSServerCache* running = ToriRSServer_ServCacheRunning();
    struct ToriRSServerReloadJob* job = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*job));
    struct ToriRSServerReloadResult* result;
    int rows;

    assert(job);
    job->srv = srv;
    job->lock = -1;
    job->client_lock = -1;
    job->begin_ms = reload_now_ms();
    job->last_poll_ms = job->begin_ms;
    result = &job->result;
    result->status = TORIRSSERVER_RELOAD_OK;
    if( !running )
    {
        refuse(result, "%s is set but this world did not boot from a server cache",
               TORIRSSERVER_SERVCACHE_ENV);
        job->done = 1;
        return job;
    }
    /* A pair is one build: half of one named and the other half left to be
     * the running one's is two builds. */
    if( !request->server_cache_dir[0] != !request->client_cache_dir[0] )
    {
        refuse(result, "the reload names %s%s but not its %s: a pair is switched whole",
               request->server_cache_dir[0] ? "the server cache " : "the client cache ",
               request->server_cache_dir[0] ? request->server_cache_dir : request->client_cache_dir,
               request->server_cache_dir[0] ? "client cache" : "server cache");
        job->done = 1;
        return job;
    }
    /* Named (an editor builds each pair into a folder of its own): switch to
     * it. Not named: the running pair's folders, re-read in place. */
    snprintf(job->dir, sizeof(job->dir), "%s",
             request->server_cache_dir[0] ? request->server_cache_dir : running->dir);
    snprintf(job->client_dir, sizeof(job->client_dir), "%s",
             request->client_cache_dir[0] ? request->client_cache_dir : running->client_dir);
    rows = request->script_dir[0] || request->group_count || request->square_count ||
           request->spawn_count;
    if( strcmp(job->dir, running->dir) != 0 )
        ToriRSServer_ReloadLine(result, "server cache: switching from %s to %s and %s%s",
                                running->dir, job->dir, job->client_dir,
                                rows ? " (the request's rows are not read: the pair is the unit)"
                                     : "");
    else
        ToriRSServer_ReloadLine(result, "server cache: re-reading %s and %s whole%s", job->dir,
                                job->client_dir,
                                rows ? " (the request's rows are not read: the rebuilt pair is "
                                       "the unit)"
                                     : "");

    /* The running world, as the worker may read it. */
    {
        struct RSCache profile = ToriRSServer_CacheProfile();
        const char* content_dir = ToriRSServer_BootContentDir();

        assert(content_dir);
        job->running_wide = RSCache_ProfileWide(&profile);
        job->maps_table = RSCache_Dat2DiskTableForGame(profile.game, RSCACHE_DAT2_TABLE_MAPS);
        snprintf(job->content_dir, sizeof(job->content_dir), "%s", content_dir);
    }
    snprintf(job->running_dir, sizeof(job->running_dir), "%s", running->dir);
    snprintf(job->running_client_dir, sizeof(job->running_client_dir), "%s",
             running->client_dir);
    job->running_names = running->names;
    job->running_master_crc = running->stamp.master_crc;
    job->running_generation = running->generation;
    snap_take(running->disk, &job->running_snap);
    if( srv->cache )
    {
        snap_take(srv->cache, &job->world_snap);
        job->world_present = 1;
    }
    job->scripts_ok = srv->scripts_ok;
    job->scripts = srv->scripts;
    job->running = running;
    job->world_cache = srv->cache;
    job->snapshot_ms = reload_now_ms() - job->begin_ms;

    job->threaded = threaded && reload_thread_start(job);
    if( !job->threaded )
    {
        /* Prepared here, on the caller's thread: its lock waits are its own. */
        tick_lock_waited();
        reload_job_prepare(job);
        job->done = 1;
    }
    return job;
}

/* Step 5, at the tick boundary. Only the JS5 store can still refuse once
 * anything is applied, and it goes first. */
static int
reload_apply(
    struct ToriRSServer* srv,
    struct ToriRSServerReloadJob* job)
{
    struct ServCacheReloadPlan* plan = &job->plan;
    struct ToriRSServerReloadResult* result = &job->result;
    char why[TORIRSSERVER_RELOAD_LINE_MAX];
    int failed = 0;
    double t = reload_now_ms();

    /* What the job prepared against is still what runs (one job at a time,
     * and nothing else swaps them; said rather than trusted). */
    if( ToriRSServer_ServCacheRunning() != job->running || srv->cache != job->world_cache ||
        (job->scripts_ok && srv->scripts != job->scripts) )
    {
        refuse(result, "the running pair changed while this reload prepared; reload again");
        return 0;
    }
    /* The checks the worker could not make (the locking rule), before
     * anything is applied. */
    if( plan->scripts_differ && !job->scripts_ok && srv->scripts_ok &&
        !ToriRSServer_ScriptsReloadPrepare(srv, plan->cache, &plan->shadow, &plan->scripts_changed,
                                           why, sizeof(why)) )
    {
        refuse(result, "scripts: %s", why);
        return 0;
    }
    if( plan->spawns_differ )
    {
        char spawn_why[1400];

        plan->spawns = ToriRSServer_ContentSpawnsStage(plan->cache, spawn_why, sizeof(spawn_why));
        if( !plan->spawns )
        {
            refuse(result, "spawns: %s", spawn_why);
            return 0;
        }
    }

    job->apply_ms[0] = reload_now_ms() - t;
    t = reload_now_ms();
    /* The JS5 store first, at this tick boundary: the CACHE_INVALIDATE below
     * goes to clients that, asking again, are served the new folder. */
    if( plan->js5 )
    {
        ToriRSServer_SessionJs5Take(plan->js5);
        plan->js5 = NULL;
    }
    else if( (plan->client_moved && !ToriRSServer_SessionJs5Switch(plan->cache->client_dir)) ||
             (!plan->client_moved && plan->client_changed && !ToriRSServer_SessionJs5Reload()) )
    {
        refuse(result, "the JS5 store does not re-validate on the rebuilt client cache %s",
               plan->cache->client_dir);
        return 0;
    }

    job->apply_ms[1] = reload_now_ms() - t;
    t = reload_now_ms();
    for( int k = 0; k < plan->kind_count; k++ )
    {
        int answer = ToriRSServer_ReloadConfigKind(srv, &plan->pack, plan->kinds[k], why,
                                                   sizeof(why));
        int pack;
        const char* name = kind_name(plan->kinds[k], &pack);

        /* Checked above: a -1 here is a loader that refused what its check
         * passed, after the kinds before it were applied. Said, not hidden. */
        if( answer < 0 )
            failed = 1;
        else
            result->groups_replaced++;
        ToriRSServer_ReloadLine(result, "config: kind %d (%s) %s%s%s", plan->kinds[k],
                                name ? name : "unnamed",
                                answer < 0 ? "FAILED to load after its check passed"
                                           : "replaced",
                                why[0] ? ": " : "", why);
    }
    if( plan->kind_count == 0 )
        ToriRSServer_ReloadLine(result, "config: no record changed");

    job->apply_ms[2] = reload_now_ms() - t;
    t = reload_now_ms();
    if( plan->shadow && plan->delta.script_count > 0 )
    {
        int32_t* ids = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)plan->delta.script_count * sizeof(*ids));

        assert(ids);
        for( int i = 0; i < plan->delta.script_count; i++ )
            ids[i] = plan->delta.scripts[i].id;
        ToriRSServer_ScriptsReloadCommitDelta(srv, plan->shadow, plan->scripts_changed, plan->cache->dir, ids,
                                              plan->delta.script_count);
        ToriMem_Free(ToriMem_ServerContent(), ids);
        plan->shadow = NULL;
        result->scripts_swapped = plan->scripts_changed;
        ToriRSServer_ReloadLine(result, "scripts: %d changed, swapped in", plan->scripts_changed);
    }
    else if( plan->shadow )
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

    job->apply_ms[3] = reload_now_ms() - t;
    t = reload_now_ms();
    if( plan->spawns )
    {
        result->spawns_changed = ToriRSServer_WorldReloadSpawnsStaged(srv, plan->spawns);
        plan->spawns = NULL;
        ToriRSServer_ReloadLine(result, "spawns: %d added or removed", result->spawns_changed);
    }
    else
        ToriRSServer_ReloadLine(result, "spawns: the mapspawns index is unchanged");

    job->apply_ms[4] = reload_now_ms() - t;
    t = reload_now_ms();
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
        /* The squares were found against both tables while the job
         * prepared (client_diff_squares), before the old handle goes. */
        ToriRSServer_CacheAdopt(srv, ToriRSServer_ServCacheTakeClient(plan->cache),
                                plan->cache->client_dir);
        if( plan->client_moved )
            ToriRSServer_WorldSetCacheDir(plan->cache->client_dir);
        /* A square with a halted zone waits for it to resume (frozen
         * zones); its clients' archives are invalidated now all the same. */
        if( plan->square_count > 0 )
            result->squares_reloaded =
                ToriRSServer_WorldReloadSquaresOrWait(srv, plan->xs, plan->zs, plan->square_count);
        if( ToriRSServer_WorldWaitingCount() > 0 )
            ToriRSServer_ReloadLine(result, "frozen zones: %d change(s) wait on halted zones",
                                    ToriRSServer_WorldWaitingCount());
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

    job->apply_ms[5] = reload_now_ms() - t;
    if( plan->pack_open )
    {
        ToriRSServer_ServPackCloseCache(&plan->pack);
        plan->pack_open = 0;
    }
    /* Where server-only ids start is the rebuilt pair's client id lists, not
     * the boot's: a record made since (Copy to new) is a client record now,
     * and the wire guard must let its id reach the clients that were just
     * told to read it. Only grows or shrinks with a config kind the reload
     * took (a varp's, which would move player slots, is a restart). */
    ToriRSServer_ContentServerOnlyBasesFromCache(plan->cache);
    ToriRSServer_ServCacheSetRunning(plan->cache);
    plan->cache = NULL;
    return !failed;
}

static void
reload_job_free(struct ToriRSServerReloadJob* job)
{
    plan_free(&job->plan);
    ToriRSServer_PackUnlock(job->client_lock);
    ToriRSServer_PackUnlock(job->lock);
    snap_free(&job->running_snap);
    snap_free(&job->world_snap);
    ToriMem_Free(ToriMem_ServerContent(), job);
}

struct ToriRSServerReloadJob*
ToriRSServer_ServCacheReloadBegin(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request)
{
    assert(srv);
    assert(request);
    return reload_job_begin(srv, request, 1);
}

int
ToriRSServer_ServCacheReloadReady(struct ToriRSServerReloadJob* job)
{
    double now = reload_now_ms();

    assert(job);
    /* Polled once a tick: the gap since the last poll is how long a tick
     * took while the job was in flight. */
    if( now - job->last_poll_ms > job->longest_tick_ms )
        job->longest_tick_ms = now - job->last_poll_ms;
    job->last_poll_ms = now;
    return __atomic_load_n(&job->done, __ATOMIC_ACQUIRE);
}

void
ToriRSServer_ServCacheReloadFinish(
    struct ToriRSServer* srv,
    struct ToriRSServerReloadJob* job,
    struct ToriRSServerReloadResult* result)
{
    double t0;
    double apply_ms;
    struct ToriRSServerReloadResult* own;

    assert(srv);
    assert(job);
    assert(result);
    assert(job->srv == srv);
    assert(__atomic_load_n(&job->done, __ATOMIC_ACQUIRE));
    own = &job->result;
    t0 = reload_now_ms();
    if( job->prepared && !reload_apply(srv, job) && own->status == TORIRSSERVER_RELOAD_OK )
        own->status = TORIRSSERVER_RELOAD_FAILED;
    plan_free(&job->plan);
    ToriRSServer_PackUnlock(job->client_lock);
    ToriRSServer_PackUnlock(job->lock);
    job->client_lock = -1;
    job->lock = -1;
    apply_ms = reload_now_ms() - t0;
    if( job->dir[0] )
        ToriRSServer_ReloadLine(own,
                                "reload: prepared in %.0f ms %s (lock waits %.0f ms); applied in "
                                "%.1f ms at the tick (+%.1f ms copying the running tables when it "
                                "started); tick lock waits %ld; longest tick %.0f ms while it "
                                "prepared",
                                job->lock_ms + job->prepare_ms,
                                job->threaded ? "off the tick" : "on the caller's thread",
                                job->lock_ms, apply_ms, job->snapshot_ms,
                                ToriRSServer_ReloadTickLockWaits(), job->longest_tick_ms);
    if( job->dir[0] )
        ToriRSServer_ReloadLine(own,
                                "reload: prepare split: open %.0f, checks %.0f, freshness %.0f, delta %.0f, "
                                "plan %.0f, scripts %.0f ms",
                                job->phase_ms[0], job->phase_ms[1], job->phase_ms[2], job->phase_ms[3],
                                job->phase_ms[4], job->phase_ms[5]);
    if( job->dir[0] && job->prepared )
        ToriRSServer_ReloadLine(own,
                                "reload: apply split: spawn staging %.1f, js5 %.1f, kinds %.1f, scripts %.1f, "
                                "spawns %.1f, client %.1f ms",
                                job->apply_ms[0], job->apply_ms[1], job->apply_ms[2], job->apply_ms[3],
                                job->apply_ms[4], job->apply_ms[5]);
    memcpy(result, own, sizeof(*result));
    reload_job_free(job);
}

void
ToriRSServer_ServCacheReloadAbandon(struct ToriRSServerReloadJob* job)
{
    if( !job )
        return;
    if( !__atomic_load_n(&job->done, __ATOMIC_ACQUIRE) )
    {
        double t0 = reload_now_ms();

        /* Shutdown: the worker reads the running script table and the
         * content tables the caller is about to free. */
        tick_lock_waited();
        while( !__atomic_load_n(&job->done, __ATOMIC_ACQUIRE) )
            reload_sleep_ms(5);
        fprintf(stderr,
                "torirsserver: reload: waited %.0f ms for a reload that was preparing; nothing "
                "applied\n",
                reload_now_ms() - t0);
    }
    reload_job_free(job);
}

void
ToriRSServer_ServCacheReload(
    struct ToriRSServer* srv,
    const struct ToriRSServerReloadRequest* request,
    struct ToriRSServerReloadResult* result)
{
    struct ToriRSServerReloadJob* job;

    assert(srv);
    assert(request);
    assert(result);
    job = reload_job_begin(srv, request, 0);
    ToriRSServer_ServCacheReloadFinish(srv, job, result);
}
