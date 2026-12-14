#include "rscache_serverpack.h"
#include "rscache_alloc.h"

#include "archive.h"
#include "checksum.h"
#include "dat2disk.h"
#include "rscache_dirkind.h"

#include <assert.h>
#include <dirent.h>
#include <inttypes.h>
#include <limits.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>

/** A dat2 idx entry is 3 bytes of length + 3 bytes of sector. */
enum
{
    SERVERPACK_IDX_ENTRY = 6,
};

static void
put_u2(
    uint8_t* at,
    uint32_t value)
{
    at[0] = (uint8_t)(value >> 8);
    at[1] = (uint8_t)value;
}

static void
put_u4(
    uint8_t* at,
    uint32_t value)
{
    at[0] = (uint8_t)(value >> 24);
    at[1] = (uint8_t)(value >> 16);
    at[2] = (uint8_t)(value >> 8);
    at[3] = (uint8_t)value;
}

static uint32_t
get_u2(const uint8_t* at)
{
    return ((uint32_t)at[0] << 8) | (uint32_t)at[1];
}

static uint32_t
get_u4(const uint8_t* at)
{
    return ((uint32_t)at[0] << 24) | ((uint32_t)at[1] << 16) | ((uint32_t)at[2] << 8) |
           (uint32_t)at[3];
}

int
RSCache_ServerPackRecordsGroup(int config_kind)
{
    assert(config_kind >= 0);
    assert(config_kind < RSCACHE_SERVERPACK_RECORDS_GROUP_OFFSET);
    return config_kind + RSCACHE_SERVERPACK_RECORDS_GROUP_OFFSET;
}

int
RSCache_ServerPackRecordsArchive(int id)
{
    assert(id >= 0);
    return id >> RSCACHE_SERVERPACK_RECORDS_SHIFT;
}

/* ---- framing ------------------------------------------------------------- */

uint32_t
RSCache_ServerPackFrame(
    enum RSCache_ServerPackKind kind,
    const uint8_t* payload,
    uint32_t payload_size,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(payload);
    assert(out);
    assert(payload_size > 0);
    assert(out_capacity >= payload_size + RSCACHE_SERVERPACK_HEADER);
    out[0] = 'S';
    out[1] = 'P';
    out[2] = RSCACHE_SERVERPACK_VERSION;
    out[3] = (uint8_t)kind;
    put_u4(out + 4, RSCache_Crc32Buffer(payload, (size_t)payload_size));
    memmove(out + RSCACHE_SERVERPACK_HEADER, payload, (size_t)payload_size);
    return payload_size + RSCACHE_SERVERPACK_HEADER;
}

int
RSCache_ServerPackUnframe(
    const uint8_t* data,
    uint32_t size,
    enum RSCache_ServerPackKind kind,
    const uint8_t** out_payload,
    uint32_t* out_payload_size)
{
    assert(data);
    assert(out_payload);
    assert(out_payload_size);
    if( size < RSCACHE_SERVERPACK_HEADER || data[0] != 'S' || data[1] != 'P' )
        return 0;
    /* Exact, not `>=`: a version this build has never seen may have changed a
     * payload grammar, and decoding it as if it had not is the silent failure
     * the version byte exists to prevent. */
    if( data[2] != RSCACHE_SERVERPACK_VERSION || data[3] != (uint8_t)kind )
        return 0;
    if( get_u4(data + 4) != RSCache_Crc32Buffer(data + RSCACHE_SERVERPACK_HEADER,
                                                (size_t)(size - RSCACHE_SERVERPACK_HEADER)) )
        return 0;
    *out_payload = data + RSCACHE_SERVERPACK_HEADER;
    *out_payload_size = size - RSCACHE_SERVERPACK_HEADER;
    return 1;
}

/* ---- name tables --------------------------------------------------------- */

uint32_t
RSCache_ServerPackNamesEncode(
    const int* ids,
    const char* const* names,
    int count,
    uint8_t* out,
    uint32_t out_capacity)
{
    uint32_t need = 2;
    uint32_t at = 2;

    assert(ids);
    assert(names);
    assert(out);
    assert(count >= 0);
    assert(count <= 0xFFFF);
    /* Sized before anything is written. */
    for( int i = 0; i < count; i++ )
        need += 4 + (uint32_t)strlen(names[i] ? names[i] : "") + 1;
    if( out_capacity < need )
        return 0;
    put_u2(out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        const char* name = names[i] ? names[i] : "";
        size_t length = strlen(name) + 1;

        put_u4(out + at, (uint32_t)ids[i]);
        at += 4;
        memcpy(out + at, name, length);
        at += (uint32_t)length;
    }
    return at;
}

int
RSCache_ServerPackNamesDecode(
    const uint8_t* data,
    uint32_t size,
    int* out_ids,
    const char** out_names,
    int max)
{
    uint32_t at = 2;
    int count;

    assert(data);
    if( size < 2 )
        return -1;
    count = (int)get_u2(data);
    for( int i = 0; i < count; i++ )
    {
        int id;
        const char* name;

        if( size - at < 5 )
            return -1;
        id = (int)get_u4(data + at);
        at += 4;
        name = (const char*)data + at;
        while( at < size && data[at] )
            at++;
        /* Terminated INSIDE the payload, or the caller gets a pointer into
         * whatever follows the archive. */
        if( at >= size )
            return -1;
        at++;
        if( i < max )
        {
            if( out_ids )
                out_ids[i] = id;
            if( out_names )
                out_names[i] = name;
        }
    }
    return count;
}

/* ---- client records ------------------------------------------------------ */

uint32_t
RSCache_ServerPackRecordsBound(
    int count,
    uint32_t body_bytes)
{
    assert(count >= 0);
    return 2 + (uint32_t)count * 8 + body_bytes;
}

uint32_t
RSCache_ServerPackRecordsEncode(
    const int* ids,
    const uint8_t* const* bodies,
    const uint32_t* sizes,
    int count,
    uint8_t* out,
    uint32_t out_capacity)
{
    uint32_t body_bytes = 0;
    uint32_t at = 2;

    assert(ids);
    assert(bodies);
    assert(sizes);
    assert(out);
    assert(count > 0);
    assert(count <= 0xFFFF);
    for( int i = 0; i < count; i++ )
    {
        assert(ids[i] >= 0);
        assert(i == 0 || ids[i] > ids[i - 1]);
        assert(RSCache_ServerPackRecordsArchive(ids[i]) == RSCache_ServerPackRecordsArchive(ids[0]));
        body_bytes += sizes[i];
    }
    assert(out_capacity >= RSCache_ServerPackRecordsBound(count, body_bytes));
    put_u2(out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        put_u4(out + at, (uint32_t)ids[i]);
        put_u4(out + at + 4, sizes[i]);
        at += 8;
        if( sizes[i] )
            memcpy(out + at, bodies[i], sizes[i]);
        at += sizes[i];
    }
    return at;
}

int
RSCache_ServerPackRecordsBegin(
    struct RSCache_ServerPackRecords* cursor,
    const uint8_t* payload,
    uint32_t payload_size)
{
    assert(cursor);
    assert(payload);
    memset(cursor, 0, sizeof(*cursor));
    if( payload_size < 2 )
        return 0;
    cursor->data = payload;
    cursor->size = payload_size;
    cursor->position = 2;
    cursor->remaining = (int)get_u2(payload);
    cursor->last_id = -1;
    return 1;
}

int
RSCache_ServerPackRecordsNext(
    struct RSCache_ServerPackRecords* cursor,
    int* out_id,
    const uint8_t** out_body,
    uint32_t* out_size)
{
    uint32_t id;
    uint32_t size;

    assert(cursor);
    assert(out_id);
    assert(out_body);
    assert(out_size);
    if( cursor->remaining == 0 )
        return cursor->position == cursor->size ? 0 : -1;
    if( cursor->size - cursor->position < 8 )
        return -1;
    id = get_u4(cursor->data + cursor->position);
    size = get_u4(cursor->data + cursor->position + 4);
    if( id > 0x7FFFFFFFu || cursor->size - cursor->position - 8 < size )
        return -1;
    /* Ascending, as written: a payload whose ids go backwards is not one the
     * writer produced. */
    if( (int)id <= cursor->last_id )
        return -1;
    cursor->last_id = (int)id;
    *out_id = (int)id;
    *out_body = cursor->data + cursor->position + 8;
    *out_size = size;
    cursor->position += 8 + size;
    cursor->remaining--;
    return 1;
}

/* ---- id lists ------------------------------------------------------------ */

uint32_t
RSCache_ServerPackIdsEncode(
    const int* ids,
    int count,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(count >= 0);
    assert(count == 0 || ids);
    assert(out);
    assert(out_capacity >= 4 + 4 * (uint32_t)count);
    put_u4(out, (uint32_t)count);
    for( int i = 0; i < count; i++ )
    {
        assert(ids[i] >= 0);
        assert(i == 0 || ids[i] > ids[i - 1]);
        put_u4(out + 4 + 4 * (uint32_t)i, (uint32_t)ids[i]);
    }
    return 4 + 4 * (uint32_t)count;
}

int
RSCache_ServerPackIdsDecode(
    const uint8_t* payload,
    uint32_t size,
    int* out_ids,
    int max)
{
    uint32_t count;
    int64_t last = -1;

    assert(payload);
    if( size < 4 )
        return -1;
    count = get_u4(payload);
    if( count > 0x7FFFFFFFu || (uint64_t)size != 4 + 4 * (uint64_t)count )
        return -1;
    for( uint32_t i = 0; i < count; i++ )
    {
        uint32_t id = get_u4(payload + 4 + 4 * i);

        if( id > 0x7FFFFFFFu || (int64_t)id <= last )
            return -1;
        last = id;
        if( out_ids && (int)i < max )
            out_ids[i] = (int)id;
    }
    return (int)count;
}

/* ---- freshness --------------------------------------------------------------- */

struct FingerprintFiles
{
    char** paths;
    int count;
    int capacity;
};

static void
fingerprint_push(
    struct FingerprintFiles* files,
    const char* path)
{
    if( files->count == files->capacity )
    {
        files->capacity = files->capacity ? files->capacity * 2 : 1024;
        files->paths = RSCACHE_REALLOC(files->paths, (size_t)files->capacity * sizeof(*files->paths));
        assert(files->paths);
    }
    files->paths[files->count] = RSCache_Strdup(path);
    assert(files->paths[files->count]);
    files->count++;
}

/* A config file of server/scripts: a config type's extension, a constant, or a
 * member index. */
static int
fingerprint_config_file(const char* name)
{
    static const char* const k_extensions[] = {
        "underlay", "overlay", "idk",    "inv",       "loc",     "enum",      "npc",
        "obj",      "param",   "seq",    "spotanim",  "varbit",  "varp",      "varc",
        "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable", "constant",
        "compack",
    };
    const char* dot = strrchr(name, '.');

    if( !dot )
        return 0;
    for( size_t i = 0; i < sizeof(k_extensions) / sizeof(k_extensions[0]); i++ )
    {
        if( strcmp(dot + 1, k_extensions[i]) == 0 )
            return 1;
    }
    return 0;
}

/* ---- entry kinds -------------------------------------------------------------- */

struct RSCache_EntryKinds
{
    uint64_t* hashes;
    char** paths; /* NULL: an empty slot */
    signed char* kinds;
    uint32_t capacity;
    uint32_t used;
};

static uint64_t
entry_kinds_hash(const char* path)
{
    uint64_t hash = 14695981039346656037ull;

    for( const char* p = path; *p; p++ )
    {
        hash ^= (uint8_t)*p;
        hash *= 1099511628211ull;
    }
    return hash;
}

/* The slot holding `path`, or the empty one it would go in. */
static uint32_t
entry_kinds_slot(
    const struct RSCache_EntryKinds* kinds,
    uint64_t hash,
    const char* path)
{
    uint32_t const mask = kinds->capacity - 1;
    uint32_t slot = (uint32_t)hash & mask;

    while( kinds->paths[slot] && (kinds->hashes[slot] != hash || strcmp(kinds->paths[slot], path) != 0) )
        slot = (slot + 1) & mask;
    return slot;
}

static void
entry_kinds_grow(struct RSCache_EntryKinds* kinds)
{
    struct RSCache_EntryKinds old = *kinds;

    kinds->capacity = old.capacity ? old.capacity * 2 : 4096;
    kinds->hashes = RSCACHE_CALLOC(kinds->capacity, sizeof(*kinds->hashes));
    kinds->paths = RSCACHE_CALLOC(kinds->capacity, sizeof(*kinds->paths));
    kinds->kinds = RSCACHE_CALLOC(kinds->capacity, sizeof(*kinds->kinds));
    assert(kinds->hashes);
    assert(kinds->paths);
    assert(kinds->kinds);
    for( uint32_t i = 0; i < old.capacity; i++ )
    {
        uint32_t slot;

        if( !old.paths[i] )
            continue;
        slot = entry_kinds_slot(kinds, old.hashes[i], old.paths[i]);
        kinds->hashes[slot] = old.hashes[i];
        kinds->paths[slot] = old.paths[i];
        kinds->kinds[slot] = old.kinds[i];
    }
    RSCACHE_FREE(old.hashes);
    RSCACHE_FREE(old.paths);
    RSCACHE_FREE(old.kinds);
}

struct RSCache_EntryKinds*
RSCache_EntryKindsNew(void)
{
    struct RSCache_EntryKinds* kinds = RSCACHE_CALLOC(1, sizeof(*kinds));

    assert(kinds);
    entry_kinds_grow(kinds);
    return kinds;
}

void
RSCache_EntryKindsFree(struct RSCache_EntryKinds* kinds)
{
    if( !kinds )
        return;
    for( uint32_t i = 0; i < kinds->capacity; i++ )
        RSCACHE_FREE(kinds->paths[i]);
    RSCACHE_FREE(kinds->hashes);
    RSCACHE_FREE(kinds->paths);
    RSCACHE_FREE(kinds->kinds);
    RSCACHE_FREE(kinds);
}

int
RSCache_EntryKindsIsDir(
    struct RSCache_EntryKinds* kinds,
    const char* path)
{
    uint64_t const hash = entry_kinds_hash(path);
    struct stat info;
    uint32_t slot;
    int kind;

    assert(kinds);
    assert(path);
    slot = entry_kinds_slot(kinds, hash, path);
    if( kinds->paths[slot] )
        return kinds->kinds[slot];
    kind = stat(path, &info) != 0 ? -1 : S_ISDIR(info.st_mode) ? 1 : 0;
    if( (kinds->used + 1) * 2 > kinds->capacity )
    {
        entry_kinds_grow(kinds);
        slot = entry_kinds_slot(kinds, hash, path);
    }
    kinds->hashes[slot] = hash;
    kinds->paths[slot] = RSCache_Strdup(path);
    assert(kinds->paths[slot]);
    kinds->kinds[slot] = (signed char)kind;
    kinds->used++;
    return kind;
}

/* Every file under `dir` (relative path `rel`), or only config files. */
static void
fingerprint_walk(
    struct FingerprintFiles* files,
    struct RSCache_EntryKinds* kinds,
    const char* srcdir,
    const char* rel,
    int configs_only,
    const char* only_extension)
{
    char dir[2048];
    DIR* handle;
    struct dirent* entry;

    snprintf(dir, sizeof(dir), "%s/%s", srcdir, rel);
    handle = opendir(dir);
    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char child[2048];
        char path[2048];
        int is_dir = -1;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(child, sizeof(child), "%s/%s", rel, entry->d_name);
        snprintf(path, sizeof(path), "%s/%s", srcdir, child);
        /* The listing's own type first: a stat() per entry was most of this
         * walk once server/scripts held ~50,000 selftest screenshots. */
        is_dir = RSCache_DirEntryKind(handle, entry);
        if( is_dir < 0 )
        {
            is_dir = RSCache_EntryKindsIsDir(kinds, path);
            if( is_dir < 0 )
                continue;
        }
        if( is_dir )
        {
            char marker[2100];
            struct stat st;

            /* A revision's own folder (holding `.revision`, docs/PACK_REVCONFIG.md
             * "One folder per kind of asset") is not this tree's: no walk enters it. */
            snprintf(marker, sizeof(marker), "%s/.revision", path);
            if( stat(marker, &st) == 0 )
                continue;
            fingerprint_walk(files, kinds, srcdir, child, configs_only, only_extension);
            continue;
        }
        if( configs_only && !fingerprint_config_file(entry->d_name) )
            continue;
        if( only_extension )
        {
            const char* dot = strrchr(entry->d_name, '.');

            if( !dot || strcmp(dot + 1, only_extension) != 0 )
                continue;
        }
        fingerprint_push(files, child);
    }
    closedir(handle);
}

/* pack/'s world folders: each folder below pack/ except a revision's own
 * (`.revision`), walked as fingerprint_walk walks it. A file at the top of
 * pack/ is not an input: there is no pack/ root (docs/PACK_REVCONFIG.md). */
static void
fingerprint_walk_pack_folders(
    struct FingerprintFiles* files,
    struct RSCache_EntryKinds* kinds,
    const char* srcdir)
{
    char dir[2048];
    DIR* handle;
    struct dirent* entry;

    snprintf(dir, sizeof(dir), "%s/pack", srcdir);
    handle = opendir(dir);
    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char child[2048];
        char path[2048];
        char marker[2100];
        struct stat st;
        int is_dir;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(child, sizeof(child), "pack/%s", entry->d_name);
        snprintf(path, sizeof(path), "%s/%s", srcdir, child);
        is_dir = RSCache_DirEntryKind(handle, entry);
        if( is_dir < 0 )
            is_dir = RSCache_EntryKindsIsDir(kinds, path);
        if( is_dir != 1 )
            continue;
        snprintf(marker, sizeof(marker), "%s/.revision", path);
        if( stat(marker, &st) == 0 )
            continue;
        fingerprint_walk(files, kinds, srcdir, child, 0, NULL);
    }
    closedir(handle);
}

static int
fingerprint_order(
    const void* a,
    const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

static uint64_t
fnv1a(
    uint64_t hash,
    const void* data,
    size_t size)
{
    const uint8_t* bytes = data;

    for( size_t i = 0; i < size; i++ )
    {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

/* Eight bytes at a time (a 200 MB tree is read on every boot), then the tail. */
static uint64_t
mix_bytes(
    uint64_t hash,
    const uint8_t* bytes,
    size_t size)
{
    size_t i = 0;

    for( ; i + 8 <= size; i += 8 )
    {
        uint64_t word;

        memcpy(&word, bytes + i, 8);
        hash ^= word;
        hash *= 0x9E3779B97F4A7C15ull;
        hash ^= hash >> 29;
    }
    return fnv1a(hash, bytes + i, size - i);
}

/* The fingerprint's file set, sorted: everything a server pack is built from. */
static void
fingerprint_collect(
    struct FingerprintFiles* files,
    struct RSCache_EntryKinds* kinds,
    const char* srcdir)
{
    memset(files, 0, sizeof(*files));
    fingerprint_walk(files, kinds, srcdir, "configs", 0, NULL);
    fingerprint_walk(files, kinds, srcdir, "fields", 0, NULL);
    fingerprint_walk_pack_folders(files, kinds, srcdir);
    fingerprint_walk(files, kinds, srcdir, "interfaces", 0, "compack");
    fingerprint_walk(files, kinds, srcdir, "server/scripts", 1, NULL);
    qsort(files->paths, (size_t)files->count, sizeof(*files->paths), fingerprint_order);
}

int
RSCache_ServerPackInputsKinds(
    const char* srcdir,
    struct RSCache_EntryKinds* kinds,
    char*** out_paths)
{
    struct FingerprintFiles files;

    assert(srcdir);
    assert(kinds);
    assert(out_paths);
    fingerprint_collect(&files, kinds, srcdir);
    *out_paths = files.paths;
    return files.count;
}

int
RSCache_ServerPackInputs(
    const char* srcdir,
    char*** out_paths)
{
    struct RSCache_EntryKinds* kinds = RSCache_EntryKindsNew();
    int const count = RSCache_ServerPackInputsKinds(srcdir, kinds, out_paths);

    RSCache_EntryKindsFree(kinds);
    return count;
}

uint64_t
RSCache_ServerPackFingerprint(const char* srcdir)
{
    enum
    {
        CHUNK = 1 << 20,
    };
    uint8_t* chunk = RSCACHE_MALLOC(CHUNK);
    struct FingerprintFiles files;
    uint64_t hash = 14695981039346656037ull;
    int version = RSCACHE_SERVERPACK_VERSION;

    assert(srcdir);
    assert(chunk);
    {
        struct RSCache_EntryKinds* kinds = RSCache_EntryKindsNew();

        fingerprint_collect(&files, kinds, srcdir);
        RSCache_EntryKindsFree(kinds);
    }

    hash = fnv1a(hash, &version, sizeof(version));
    for( int i = 0; i < files.count; i++ )
    {
        char path[2048];
        FILE* file;
        int64_t size = 0;

        snprintf(path, sizeof(path), "%s/%s", srcdir, files.paths[i]);
        hash = fnv1a(hash, files.paths[i], strlen(files.paths[i]) + 1);
        /* The bytes, not the modification time: a pack shipped in a zip, or a tree
         * freshly checked out, has new mtimes and the same content. */
        file = fopen(path, "rb");
        if( file )
        {
            size_t got;

            while( (got = fread(chunk, 1, CHUNK, file)) > 0 )
            {
                hash = mix_bytes(hash, chunk, got);
                size += (int64_t)got;
            }
            fclose(file);
        }
        else
            size = -1;
        hash = fnv1a(hash, &size, sizeof(size));
        RSCACHE_FREE(files.paths[i]);
    }
    RSCACHE_FREE(files.paths);
    RSCACHE_FREE(chunk);
    return hash;
}

int
RSCache_ServerPackStampWrite(
    const char* dir,
    const struct RSCache_ServerPackStamp* stamp)
{
    char path[1100];
    FILE* file;

    assert(dir);
    assert(stamp);
    snprintf(path, sizeof(path), "%s/stamp.txt", dir);
    file = fopen(path, "wb");
    if( !file )
        return 0;
    fprintf(file, "serverpack %d\nfingerprint %016" PRIx64 "\nwriter %016" PRIx64 "\n",
            RSCACHE_SERVERPACK_VERSION, stamp->fingerprint, stamp->writer);
    fclose(file);
    return 1;
}

int
RSCache_ServerPackStampRead(
    const char* dir,
    struct RSCache_ServerPackStamp* stamp)
{
    char path[1100];
    char line[256];
    FILE* file;
    int version = -1;
    int have_fingerprint = 0;

    assert(dir);
    assert(stamp);
    memset(stamp, 0, sizeof(*stamp));
    snprintf(path, sizeof(path), "%s/stamp.txt", dir);
    file = fopen(path, "rb");
    if( !file )
        return 0;
    while( fgets(line, sizeof(line), file) )
    {
        if( sscanf(line, "serverpack %d", &version) == 1 )
            continue;
        if( sscanf(line, "fingerprint %" SCNx64, &stamp->fingerprint) == 1 )
        {
            have_fingerprint = 1;
            continue;
        }
        if( sscanf(line, "writer %" SCNx64, &stamp->writer) == 1 )
            continue;
    }
    fclose(file);
    return version == RSCACHE_SERVERPACK_VERSION && have_fingerprint;
}

/* ---- reading the directory ------------------------------------------------ */

int
RSCache_ServerPackOpen(
    struct RSCache_ServerPack* pack,
    const char* dir)
{
    char path[1100];

    assert(pack);
    assert(dir);
    memset(pack, 0, sizeof(*pack));
    snprintf(pack->dir, sizeof(pack->dir), "%s", dir);
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", pack->dir);
    pack->dat2 = fopen(path, "rb");
    return pack->dat2 != NULL;
}

void
RSCache_ServerPackClose(struct RSCache_ServerPack* pack)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !pack )
        return;
    if( pack->dat2 )
        fclose(pack->dat2);
    for( int i = 0; i < pack->idx_count; i++ )
        RSCACHE_FREE(pack->idx[i].bytes);
    RSCACHE_FREE(pack->window);
    memset(pack, 0, sizeof(*pack));
}

static struct RSCache_ServerPackIdx*
idx_for_group(
    struct RSCache_ServerPack* pack,
    int group)
{
    char path[1100];
    struct RSCache_ServerPackIdx* idx;
    FILE* file;
    long size;

    for( int i = 0; i < pack->idx_count; i++ )
    {
        if( pack->idx[i].group == group )
            return &pack->idx[i];
    }
    assert(pack->idx_count < (int)(sizeof(pack->idx) / sizeof(pack->idx[0])));

    /* A group with no idx file is recorded too (bytes NULL, 0 entries), so a
     * scan over an absent group asks the filesystem once, not per id. The
     * file is read whole (the struct's note says why). */
    idx = &pack->idx[pack->idx_count++];
    idx->group = group;
    snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", pack->dir, group);
    file = fopen(path, "rb");
    if( !file )
        return idx;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size >= SERVERPACK_IDX_ENTRY )
    {
        idx->bytes = RSCACHE_MALLOC((size_t)size);
        assert(idx->bytes);
        idx->entries = (int)(fread(idx->bytes, 1, (size_t)size, file) / SERVERPACK_IDX_ENTRY);
    }
    fclose(file);
    return idx;
}

int
RSCache_ServerPackEntryCount(
    struct RSCache_ServerPack* pack,
    int group)
{
    assert(pack);
    return idx_for_group(pack, group)->entries;
}

/** RSCache_Dat2DiskSectorRead from the pack's window of its dat2: refilled
 *  (one seek, one read of up to RSCACHE_SERVERPACK_WINDOW bytes) when the
 *  bytes asked for are not all in it. */
static int
serverpack_window_read(
    void* user,
    uint64_t offset,
    uint8_t* out,
    int size)
{
    struct RSCache_ServerPack* pack = user;
    uint64_t const end = offset + (uint64_t)size;

    assert(size >= 0);
    assert(size <= RSCACHE_SERVERPACK_WINDOW);
    if( !pack->window )
    {
        pack->window = RSCACHE_MALLOC(RSCACHE_SERVERPACK_WINDOW);
        assert(pack->window);
        pack->window_size = 0;
    }
    if( offset < pack->window_at || end > pack->window_at + (uint64_t)pack->window_size )
    {
        size_t got;
#ifdef _WIN32
        if( offset > (uint64_t)INT64_MAX || _fseeki64(pack->dat2, (__int64)offset, SEEK_SET) != 0 )
            return -1;
#else
        if( offset > (uint64_t)LONG_MAX || fseek(pack->dat2, (long)offset, SEEK_SET) != 0 )
            return -1;
#endif
        got = fread(pack->window, 1, RSCACHE_SERVERPACK_WINDOW, pack->dat2);
        pack->window_at = offset;
        pack->window_size = (int)got;
    }
    {
        uint64_t const from = offset - pack->window_at;
        int n = pack->window_size - (int)from;
        if( n > size )
            n = size;
        if( n <= 0 )
            return 0;
        memcpy(out, pack->window + from, (size_t)n);
        return n;
    }
}

int
RSCache_ServerPackRead(
    struct RSCache_ServerPack* pack,
    int group,
    int archive_id,
    enum RSCache_ServerPackKind kind,
    void** out_owned,
    const uint8_t** out_payload,
    uint32_t* out_size)
{
    struct RSCache_ServerPackIdx* idx;
    struct RSCache_Dat2DiskIndexRecord record = { 0 };
    struct RSCache_Dat2DiskArchive archive = { 0 };

    assert(pack);
    assert(pack->dat2);
    assert(out_owned);
    assert(out_payload);
    assert(out_size);
    *out_owned = NULL;
    idx = idx_for_group(pack, group);
    if( !idx->bytes || archive_id < 0 || archive_id >= idx->entries )
        return RSCACHE_SERVERPACK_ABSENT;
    /* Zero is "no such archive", not corruption: the idx zero-fills the gaps
     * between the ids that exist. A damaged archive shows only once there are
     * bytes to hold to the header, below. */
    {
        const uint8_t* at = idx->bytes + (size_t)archive_id * SERVERPACK_IDX_ENTRY;
        record.length = (at[0] << 16) | (at[1] << 8) | at[2];
        record.sector = (at[3] << 16) | (at[4] << 8) | at[5];
    }
    if( record.sector <= 0 || record.length <= 0 )
        return RSCACHE_SERVERPACK_ABSENT;
    if( RSCache_Dat2DiskDat2ReadArchiveVia(serverpack_window_read, pack, group, archive_id, record.sector,
                                           record.length, &archive) != 0 )
        return RSCACHE_SERVERPACK_INVALID;
    if( !RSCache_ArchiveDecryptDecompress(&archive, NULL) ||
        !RSCache_ServerPackUnframe((const uint8_t*)archive.data, (uint32_t)archive.data_size,
                                   kind, out_payload, out_size) )
    {
        RSCACHE_FREE(archive.data);
        return RSCACHE_SERVERPACK_INVALID;
    }
    *out_owned = archive.data;
    return 1;
}
