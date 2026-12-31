/*
 * ToriRSServer_ServCacheScriptsLoad (torirs_server_servcache.h): the server
 * cache's scripts into a script provider. Its own file because it is the one
 * part of the server cache that needs the script VM: the server pack's door
 * (torirs_server_servpack.c) links the rest into tools and tests that carry no
 * VM.
 */
#include "mem/torirs_mem.h"
#include "torirs_server_servcache.h"

#include "serverscript/ssvm_provider.h"
#include "devstore/devstore.h"

#include "dat2disk.h"
#include "reference_table.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t
get32(const uint8_t* in)
{
    return (uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3];
}

struct ScriptsBlobs
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache_ReferenceTable* table;
    int index;
    /** The last body handed out; freed at the next. */
    struct TorirsPack_GroupFiles current;
};

static int
scripts_blob(
    void* context,
    int32_t id,
    const uint8_t** out_body,
    size_t* out_size)
{
    struct ScriptsBlobs* blobs = (struct ScriptsBlobs*)context;

    TorirsPack_GroupFilesFree(&blobs->current);
    if( id >= blobs->table->archive_count || !RSCache_ReferenceTableHasArchive(blobs->table, id) )
        return 0;
    if( !TorirsPack_GroupFilesLoad(blobs->disk, blobs->index, id, &blobs->current) ||
        blobs->current.count != 1 || blobs->current.ids[0] != 0 )
        return -1;
    *out_body = blobs->current.data[0];
    *out_size = blobs->current.sizes[0];
    return 1;
}

/* A reload's shadow table from a delta (ToriRSServer_ServCacheScriptsLoadDelta):
 * the scripts the delta lists come from the rebuilt cache; every other one is
 * the running table's own body, shared (SSVM_ProviderDerive) -- no read, no
 * decompression, no decode of the tens of thousands nothing changed. */
struct ScriptsDeltaBlobs
{
    struct ScriptsBlobs cache;
    struct SSVM_Provider* running;
    /** Ascending ids the delta lists, and whether each is a removal. */
    const int32_t* ids;
    const char* removed;
    int count;
};

/* Every script of the cache on `disk` (named `dir` in reports); with
 * `delta`, only the listed ones are read from it (SSVM_ProviderDerive). */
static int
scripts_load_any(
    struct RSCache_Dat2Disk* disk,
    const char* dir,
    struct SSVM_Provider* provider,
    struct ScriptsDeltaBlobs* delta,
    struct SSVM_Error* err);

static int
scripts_load(
    struct RSCache_Dat2Disk* disk,
    const char* dir,
    struct SSVM_Provider* provider,
    struct SSVM_Error* err)
{
    return scripts_load_any(disk, dir, provider, NULL, err);
}

static int
scripts_load_any(
    struct RSCache_Dat2Disk* disk,
    const char* dir,
    struct SSVM_Provider* provider,
    struct ScriptsDeltaBlobs* delta,
    struct SSVM_Error* err)
{
    struct ScriptsBlobs blobs;
    struct TorirsPack_GroupFiles info;
    int index = 0;
    int group = 0;
    int at_info;
    int at_index;
    int at_dbg;
    int ok;

    memset(provider, 0, sizeof(*provider));
    memset(&blobs, 0, sizeof(blobs));
    blobs.disk = disk;
    if( !TorirsPack_FindNamedGroup(blobs.disk, TORIRSPACK_GROUP_SCRIPTS, &index, &group) ||
        !TorirsPack_GroupFilesLoad(blobs.disk, index, group, &info) )
        return SSVM_ErrorSet(err, -1, -1,
                             "the server cache %s has no `%s` group: it was built from a tree "
                             "with no compiled scripts",
                             dir, TORIRSPACK_GROUP_SCRIPTS);
    at_info = TorirsPack_GroupFilesFind(&info, TORIRSPACK_SCRIPTS_FILE_INFO);
    at_index = TorirsPack_GroupFilesFind(&info, TORIRSPACK_SCRIPTS_FILE_INDEX);
    at_dbg = TorirsPack_GroupFilesFind(&info, TORIRSPACK_SCRIPTS_FILE_DBG);
    if( at_info < 0 || at_index < 0 || info.sizes[at_info] != TORIRSPACK_SCRIPTS_INFO_SIZE ||
        info.sizes[at_index] != 4 )
    {
        TorirsPack_GroupFilesFree(&info);
        return SSVM_ErrorSet(err, -1, -1,
                             "the server cache %s: the `%s` group lacks its header or its index",
                             dir, TORIRSPACK_GROUP_SCRIPTS);
    }
    blobs.index = (int)get32(info.data[at_index]);
    blobs.table = RSCache_Dat2DiskReferenceTable(blobs.disk, blobs.index);
    if( !blobs.table )
    {
        TorirsPack_GroupFilesFree(&info);
        return SSVM_ErrorSet(err, -1, -1, "the server cache %s has no scripts index %d", dir,
                             blobs.index);
    }
    if( delta )
    {
        ok = SSVM_ProviderDerive(provider, delta->running, (int32_t)get32(info.data[at_info]),
                                 (int32_t)get32(info.data[at_info] + 4), delta->ids, delta->removed, delta->count,
                                 scripts_blob, &blobs, err);
    }
    else
        ok = SSVM_ProviderLoadBlobs(provider, (int32_t)get32(info.data[at_info]),
                                    (int32_t)get32(info.data[at_info] + 4), scripts_blob, &blobs, err);
    TorirsPack_GroupFilesFree(&blobs.current);
    /* Optional, as script.dbg beside script.dat is: only the debugger reads
     * it. */
    if( ok && at_dbg >= 0 )
        SSVM_ProviderLoadLocalNames(provider, (const char*)info.data[at_dbg], info.sizes[at_dbg]);
    TorirsPack_GroupFilesFree(&info);
    return ok;
}

int
ToriRSServer_ServCacheScriptsLoad(
    const char* dir,
    struct SSVM_Provider* provider,
    struct SSVM_Error* err)
{
    struct RSCache_Dat2Disk* disk;
    int ok;

    assert(dir);
    assert(provider);
    memset(provider, 0, sizeof(*provider));
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    if( !disk )
        return SSVM_ErrorSet(err, -1, -1, "the server cache %s is not a dat2 cache", dir);
    ok = scripts_load(disk, dir, provider, err);
    RSCache_Dat2DiskFree(disk);
    return ok;
}

int
ToriRSServer_ServCacheScriptsLoadFrom(
    const struct ToriRSServerCache* cache,
    struct SSVM_Provider* provider,
    struct SSVM_Error* err)
{
    int ok;
    int at;

    assert(cache);
    assert(cache->disk);
    assert(provider);
    ok = scripts_load(cache->disk, cache->dir, provider, err);
    /* sscompile's manifest: each source file's hash, for the debugger's
     * "does this file match the build" (it keeps no generation; the debugger
     * numbers the tables itself then). A store's generation keeps it per
     * compile unit in its own index (devstore.h, index 35), read whole here
     * once; a packed cache, as file 1 of its `inputs` group. */
    if( ok && cache->generation )
    {
        char* text = NULL;
        size_t size = 0;
        if( DevStore_ScriptsManifestText(cache->dir, &text, &size) )
            SSVM_ProviderLoadManifest(provider, text, size);
        ToriMem_Free(ToriMem_ServerContent(), text);
        return ok;
    }
    at = TorirsPack_GroupFilesFind(&cache->inputs, TORIRSPACK_INPUTS_FILE_SCRIPTS);
    if( ok && at >= 0 )
        SSVM_ProviderLoadManifest(provider, (const char*)cache->inputs.data[at], cache->inputs.sizes[at]);
    return ok;
}

int
ToriRSServer_ServCacheScriptsLoadDelta(
    const struct ToriRSServerCache* cache,
    struct SSVM_Provider* running,
    const int32_t* ids,
    const char* removed,
    int count,
    struct SSVM_Provider* provider,
    struct SSVM_Error* err)
{
    struct ScriptsDeltaBlobs delta;
    int ok;
    int at;

    assert(cache);
    assert(cache->disk);
    assert(running);
    assert(ids || count == 0);
    assert(provider);
    memset(&delta, 0, sizeof(delta));
    delta.running = running;
    delta.ids = ids;
    delta.removed = removed;
    delta.count = count;
    ok = scripts_load_any(cache->disk, cache->dir, provider, &delta, err);
    /* The source hashes: a packed cache carries the whole manifest; a
     * generation, one group per compile unit, of which only the units of the
     * scripts the delta lists are read (the running table's hashes stay
     * right for every other unit). */
    at = cache->generation ? -1 : TorirsPack_GroupFilesFind(&cache->inputs, TORIRSPACK_INPUTS_FILE_SCRIPTS);
    if( ok && at >= 0 )
        SSVM_ProviderLoadManifest(provider, (const char*)cache->inputs.data[at], cache->inputs.sizes[at]);
    else if( ok && running->unit_count > 0 )
    {
        /* A generation keeps its manifest per compile unit (devstore.h,
         * index 35); until that is read here, the running table's hashes
         * carry over (a changed unit's hash is then the old one: its
         * breakpoints wait for the file's checksum, as a stale file's do). */
        size_t size = 64;
        char* text;
        size_t at = 0;

        for( int i = 0; i < running->unit_count; i++ )
            size += strlen(running->units[i].path) + 48;
        text = ToriMem_Alloc(ToriMem_ServerContent(), size);
        assert(text);
        for( int i = 0; i < running->unit_count; i++ )
            at += (size_t)snprintf(text + at, size - at, "unit 0 %016llx %s\n",
                                   (unsigned long long)running->units[i].hash, running->units[i].path);
        SSVM_ProviderLoadManifest(provider, text, at);
        ToriMem_Free(ToriMem_ServerContent(), text);
    }
    if( ok && cache->generation )
        for( int i = 0; i < count; i++ )
        {
            const struct SSVM_Script* script = SSVM_ProviderGet(provider, ids[i]);
            struct SSVM_Provider unit;
            char* rows = NULL;
            size_t size = 0;

            if( !script || !script->source_path || removed[i] ||
                DevStore_ScriptsManifestUnit(cache->dir, script->source_path, &rows, &size) != 1 )
                continue;
            memset(&unit, 0, sizeof(unit));
            if( SSVM_ProviderLoadManifest(&unit, rows, size) > 0 )
                for( int u = 0; u < provider->unit_count; u++ )
                    if( strcmp(provider->units[u].path, unit.units[0].path) == 0 )
                        provider->units[u].hash = unit.units[0].hash;
            SSVM_ProviderFree(&unit);
            ToriMem_Free(ToriMem_ServerContent(), rows);
        }
    return ok;
}
