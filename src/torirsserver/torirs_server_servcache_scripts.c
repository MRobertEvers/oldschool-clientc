/*
 * ToriRSServer_ServCacheScriptsLoad (torirs_server_servcache.h): the server
 * cache's scripts into a script provider. Its own file because it is the one
 * part of the server cache that needs the script VM: the server pack's door
 * (torirs_server_servpack.c) links the rest into tools and tests that carry no
 * VM.
 */
#include "torirs_server_servcache.h"

#include "serverscript/ssvm_provider.h"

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
 * the running table's own body, encoded again in memory -- no read, no
 * decompression of the tens of thousands of groups nothing changed. */
struct ScriptsDeltaBlobs
{
    struct ScriptsBlobs cache;
    const struct SSVM_Provider* running;
    /** Ascending ids the delta lists, and whether each is a removal. */
    const int32_t* ids;
    const char* removed;
    int count;
    uint8_t* buffer;
    size_t capacity;
};

static int
scripts_delta_blob(
    void* context,
    int32_t id,
    const uint8_t** out_body,
    size_t* out_size)
{
    struct ScriptsDeltaBlobs* blobs = (struct ScriptsDeltaBlobs*)context;
    const struct SSVM_Script* script;
    struct SSVM_Error err;
    size_t length = 0;
    int lo = 0;
    int hi = blobs->count - 1;

    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;

        if( blobs->ids[mid] == id )
            return blobs->removed[mid] ? 0 : scripts_blob(&blobs->cache, id, out_body, out_size);
        if( blobs->ids[mid] < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    script = SSVM_ProviderGet(blobs->running, id);
    if( !script )
        return 0;
    SSVM_ErrorClear(&err);
    if( !SSVM_ScriptEncode(script, NULL, 0, &length, &err) )
        return -1;
    if( length > blobs->capacity )
    {
        blobs->capacity = length * 2;
        blobs->buffer = realloc(blobs->buffer, blobs->capacity);
        assert(blobs->buffer);
    }
    if( !SSVM_ScriptEncode(script, blobs->buffer, blobs->capacity, &length, &err) )
        return -1;
    *out_body = blobs->buffer;
    *out_size = length;
    return 1;
}

/* Every script of the cache on `disk` (named `dir` in reports); with
 * `delta`, only the listed ones are read from it (scripts_delta_blob). */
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
        delta->cache = blobs;
        ok = SSVM_ProviderLoadBlobs(provider, (int32_t)get32(info.data[at_info]),
                                    (int32_t)get32(info.data[at_info] + 4), scripts_delta_blob, delta, err);
        blobs.current = delta->cache.current;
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
    /* The stored copy of sscompile's manifest: each source file's hash, for
     * the debugger's "does this file match the build" (it keeps no
     * generation; the debugger numbers the tables itself then). */
    at = TorirsPack_GroupFilesFind(&cache->inputs, TORIRSPACK_INPUTS_FILE_SCRIPTS);
    if( ok && at >= 0 )
        SSVM_ProviderLoadManifest(provider, (const char*)cache->inputs.data[at], cache->inputs.sizes[at]);
    return ok;
}

int
ToriRSServer_ServCacheScriptsLoadDelta(
    const struct ToriRSServerCache* cache,
    const struct SSVM_Provider* running,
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
    free(delta.buffer);
    /* The running table's source hashes stay right for every unit the delta
     * did not recompile; a packed cache carries the whole manifest. */
    at = TorirsPack_GroupFilesFind(&cache->inputs, TORIRSPACK_INPUTS_FILE_SCRIPTS);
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
        text = malloc(size);
        assert(text);
        for( int i = 0; i < running->unit_count; i++ )
            at += (size_t)snprintf(text + at, size - at, "unit 0 %016llx %s\n",
                                   (unsigned long long)running->units[i].hash, running->units[i].path);
        SSVM_ProviderLoadManifest(provider, text, at);
        free(text);
    }
    return ok;
}
