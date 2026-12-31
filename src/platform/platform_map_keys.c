/*
 * THE PLATFORM'S MAP KEY STORE (platform/platform_map_keys.h).
 */
#include "platform/platform_map_keys.h"

#include "mem/torirs_mem.h"

#include "xtea_config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

struct MapKeyEntry
{
    int mapsquare;
    uint8_t has[3];     /* by source */
    uint8_t refused[3]; /* by source */
    int32_t key[3][4];  /* by source */
};

struct ToriPlatform_MapKeys
{
    struct MapKeyEntry* entries;
    int count;
    int cap;
};

struct ToriPlatform_MapKeys*
ToriPlatform_MapKeys_New(void)
{
    struct ToriPlatform_MapKeys* keys = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*keys));

    assert(keys);
    return keys;
}

void
ToriPlatform_MapKeys_Free(struct ToriPlatform_MapKeys* keys)
{
    if( !keys )
        return;
    ToriMem_Free(ToriMem_Net(), keys->entries);
    ToriMem_Free(ToriMem_Net(), keys);
}

static struct MapKeyEntry*
entry_find(
    struct ToriPlatform_MapKeys const* keys,
    int mapsquare)
{
    for( int i = 0; i < keys->count; i++ )
        if( keys->entries[i].mapsquare == mapsquare )
            return &keys->entries[i];
    return NULL;
}

static struct MapKeyEntry*
entry_get(
    struct ToriPlatform_MapKeys* keys,
    int mapsquare)
{
    struct MapKeyEntry* entry = entry_find(keys, mapsquare);

    if( entry )
        return entry;
    if( keys->count == keys->cap )
    {
        int const cap = keys->cap ? keys->cap * 2 : 256;

        keys->entries = ToriMem_Realloc(ToriMem_Net(), keys->entries, (size_t)cap * sizeof(*keys->entries));
        assert(keys->entries);
        keys->cap = cap;
    }
    entry = &keys->entries[keys->count++];
    memset(entry, 0, sizeof(*entry));
    entry->mapsquare = mapsquare;
    return entry;
}

/* The source whose key a square answers with: LOADED, else SENT, neither
 * refused; NONE. */
static int
entry_effective(struct MapKeyEntry const* entry)
{
    assert(entry);
    if( entry->has[TORIPLATFORM_MAP_KEY_LOADED] && !entry->refused[TORIPLATFORM_MAP_KEY_LOADED] )
        return TORIPLATFORM_MAP_KEY_LOADED;
    if( entry->has[TORIPLATFORM_MAP_KEY_SENT] && !entry->refused[TORIPLATFORM_MAP_KEY_SENT] )
        return TORIPLATFORM_MAP_KEY_SENT;
    return TORIPLATFORM_MAP_KEY_NONE;
}

static int
key_is_zero(int32_t const key[4])
{
    return key[0] == 0 && key[1] == 0 && key[2] == 0 && key[3] == 0;
}

int
ToriPlatform_MapKeys_Put(
    struct ToriPlatform_MapKeys* keys,
    int map_x,
    int map_z,
    int32_t const key[4],
    int source)
{
    struct MapKeyEntry* entry;
    int32_t before[4] = { 0 };
    int had;
    int now;

    assert(keys);
    assert(key);
    assert(source == TORIPLATFORM_MAP_KEY_LOADED || source == TORIPLATFORM_MAP_KEY_SENT);
    if( key_is_zero(key) )
        return 0;
    entry = entry_get(keys, ToriPlatform_MapKeys_Square(map_x, map_z));
    had = entry_effective(entry);
    if( had != TORIPLATFORM_MAP_KEY_NONE )
        memcpy(before, entry->key[had], sizeof(before));
    /* The same key again is not news, and a key refused once stays refused:
     * it was proven not to open this cache's archive. */
    if( entry->has[source] && memcmp(entry->key[source], key, sizeof(entry->key[source])) == 0 )
        return 0;
    entry->has[source] = 1;
    entry->refused[source] = 0;
    memcpy(entry->key[source], key, sizeof(entry->key[source]));
    now = entry_effective(entry);
    return had == TORIPLATFORM_MAP_KEY_NONE || memcmp(before, entry->key[now], sizeof(before)) != 0;
}

int
ToriPlatform_MapKeys_Get(
    struct ToriPlatform_MapKeys const* keys,
    int map_x,
    int map_z,
    int32_t out[4],
    int* source)
{
    struct MapKeyEntry const* entry;
    int which;

    assert(keys);
    assert(out);
    entry = entry_find(keys, ToriPlatform_MapKeys_Square(map_x, map_z));
    /* A square the store has never heard of has no key: the common answer
     * for a square xteas.json leaves out and no REBUILD has keyed yet (the
     * mine under Tutorial Island at revision 1). */
    which = entry ? entry_effective(entry) : TORIPLATFORM_MAP_KEY_NONE;
    if( source )
        *source = which;
    if( which == TORIPLATFORM_MAP_KEY_NONE )
        return 0;
    memcpy(out, entry->key[which], 4 * sizeof(int32_t));
    return 1;
}

int
ToriPlatform_MapKeys_Refuse(
    struct ToriPlatform_MapKeys* keys,
    int map_x,
    int map_z,
    int32_t const key[4])
{
    struct MapKeyEntry* entry;
    int had;
    int changed = 0;

    assert(keys);
    assert(key);
    entry = entry_find(keys, ToriPlatform_MapKeys_Square(map_x, map_z));
    if( !entry )
        return 0;
    had = entry_effective(entry);
    for( int s = TORIPLATFORM_MAP_KEY_LOADED; s <= TORIPLATFORM_MAP_KEY_SENT; s++ )
    {
        if( entry->has[s] && !entry->refused[s] &&
            memcmp(entry->key[s], key, sizeof(entry->key[s])) == 0 )
        {
            entry->refused[s] = 1;
            changed |= s == had;
        }
    }
    return changed;
}

int
ToriPlatform_MapKeys_Count(struct ToriPlatform_MapKeys const* keys)
{
    int n = 0;

    assert(keys);
    for( int i = 0; i < keys->count; i++ )
        n += entry_effective(&keys->entries[i]) != TORIPLATFORM_MAP_KEY_NONE;
    return n;
}

int
ToriPlatform_MapKeys_LoadFile(
    struct ToriPlatform_MapKeys* keys,
    char const* path)
{
    struct RSCache_XteaTable* table;
    int n = 0;

    assert(keys);
    assert(path);
    table = RSCache_XteaTableLoad(path);
    if( !table )
        return -1;
    for( int i = 0; i < RSCache_XteaTableCount(table); i++ )
    {
        int map_x;
        int map_z;
        int32_t key[4];

        if( !RSCache_XteaTableEntry(table, i, &map_x, &map_z, key) )
            continue;
        ToriPlatform_MapKeys_Put(keys, map_x, map_z, key, TORIPLATFORM_MAP_KEY_LOADED);
        n++;
    }
    RSCache_XteaTableFree(table);
    return n;
}

/* ---- the persisted form ---------------------------------------------------- */

void
ToriPlatform_MapKeys_Encode(
    int32_t const key[4],
    uint8_t out[TORIPLATFORM_MAP_KEY_BYTES])
{
    assert(key);
    assert(out);
    for( int i = 0; i < 4; i++ )
    {
        uint32_t const v = (uint32_t)key[i];

        out[i * 4 + 0] = (uint8_t)(v & 0xff);
        out[i * 4 + 1] = (uint8_t)((v >> 8) & 0xff);
        out[i * 4 + 2] = (uint8_t)((v >> 16) & 0xff);
        out[i * 4 + 3] = (uint8_t)((v >> 24) & 0xff);
    }
}

int
ToriPlatform_MapKeys_Decode(
    uint8_t const* bytes,
    int size,
    int32_t out[4])
{
    assert(out);
    if( size != TORIPLATFORM_MAP_KEY_BYTES )
        return 0;
    assert(bytes);
    for( int i = 0; i < 4; i++ )
        out[i] = (int32_t)((uint32_t)bytes[i * 4] | ((uint32_t)bytes[i * 4 + 1] << 8) |
                           ((uint32_t)bytes[i * 4 + 2] << 16) | ((uint32_t)bytes[i * 4 + 3] << 24));
    return !key_is_zero(out);
}

/*
 * The native file: "TMK1", a u32 count (little-endian), then per square a u32
 * mapsquare and its 16-byte record, sorted by square.
 */
#define MAP_KEYS_FILE_MAGIC "TMK1"
#define MAP_KEYS_FILE_ENTRY (4 + TORIPLATFORM_MAP_KEY_BYTES)
#define MAP_KEYS_FILE_MAX 65536

int
ToriPlatform_MapKeys_FilePath(
    char const* cache_dir,
    char* out,
    size_t cap)
{
    char trimmed[1024];
    char const* base;
    char const* root;
    size_t len;

    assert(cache_dir);
    assert(out);
    snprintf(trimmed, sizeof(trimmed), "%s", cache_dir);
    len = strlen(trimmed);
    while( len > 1 && (trimmed[len - 1] == '/' || trimmed[len - 1] == '\\') )
        trimmed[--len] = '\0';
    base = trimmed;
    for( char const* scan = trimmed; *scan; scan++ )
        if( *scan == '/' || *scan == '\\' )
            base = scan + 1;
    if( len == 0 || base[0] == '\0' || strcmp(base, ".") == 0 || strcmp(base, "..") == 0 )
        return 0;
    root = getenv("TORIRS_DERIVED_DIR");
    if( root && root[0] )
        snprintf(out, cap, "%s/%s/map_keys.bin", root, base);
    else
        snprintf(out, cap, "%s.derived/map_keys.bin", trimmed);
    return 1;
}

static uint32_t
rd_u32(uint8_t const* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void
wr_u32(
    uint8_t* p,
    uint32_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)((v >> 24) & 0xff);
}

/* The file's entries (ToriMem_Net, the caller's) and their count; 0 entries
 * (NULL) when it is absent or not one. */
static uint8_t*
file_entries(
    char const* path,
    int* count)
{
    FILE* fp = fopen(path, "rb");
    uint8_t head[8];
    uint8_t* entries;
    uint32_t n;

    *count = 0;
    if( !fp )
        return NULL;
    if( fread(head, 1, sizeof(head), fp) != sizeof(head) || memcmp(head, MAP_KEYS_FILE_MAGIC, 4) != 0 )
    {
        fclose(fp);
        return NULL;
    }
    n = rd_u32(head + 4);
    if( n == 0 || n > MAP_KEYS_FILE_MAX )
    {
        fclose(fp);
        return NULL;
    }
    entries = ToriMem_Calloc(ToriMem_Net(), 1, (size_t)n * MAP_KEYS_FILE_ENTRY);
    assert(entries);
    if( fread(entries, MAP_KEYS_FILE_ENTRY, n, fp) != n )
    {
        fclose(fp);
        ToriMem_Free(ToriMem_Net(), entries);
        return NULL;
    }
    fclose(fp);
    *count = (int)n;
    return entries;
}

int
ToriPlatform_MapKeys_FileRead(
    char const* path,
    int mapsquare,
    int32_t out[4])
{
    int count;
    uint8_t* entries;
    int found = 0;

    assert(path);
    assert(out);
    entries = file_entries(path, &count);
    for( int i = 0; i < count && !found; i++ )
        if( (int)rd_u32(entries + i * MAP_KEYS_FILE_ENTRY) == mapsquare )
            found = ToriPlatform_MapKeys_Decode(entries + i * MAP_KEYS_FILE_ENTRY + 4,
                                                TORIPLATFORM_MAP_KEY_BYTES, out);
    ToriMem_Free(ToriMem_Net(), entries);
    return found;
}

static void
dir_of_mkdirs(char const* path)
{
    char dir[1100];
    size_t len;

    snprintf(dir, sizeof(dir), "%s", path);
    len = strlen(dir);
    while( len > 0 && dir[len - 1] != '/' && dir[len - 1] != '\\' )
        dir[--len] = '\0';
    for( size_t i = 1; i < len; i++ )
    {
        if( dir[i] == '/' || dir[i] == '\\' )
        {
            char const saved = dir[i];

            dir[i] = '\0';
#if defined(_WIN32)
            _mkdir(dir);
#else
            mkdir(dir, 0755);
#endif
            dir[i] = saved;
        }
    }
}

int
ToriPlatform_MapKeys_FileWrite(
    char const* path,
    int mapsquare,
    int32_t const* key)
{
    static int s_logged;
    int count;
    uint8_t* entries = file_entries(path, &count);
    uint8_t* out;
    int n = 0;
    int placed = 0;
    char temp[1200];
    FILE* fp;
    int ok;

    assert(path);
    out = ToriMem_Calloc(ToriMem_Net(), 1, 8 + (size_t)(count + 1) * MAP_KEYS_FILE_ENTRY);
    assert(out);
    memcpy(out, MAP_KEYS_FILE_MAGIC, 4);
    /* The entries in square order, this square's replaced, inserted or
     * dropped. */
    for( int i = 0; i <= count; i++ )
    {
        int const sq = i < count ? (int)rd_u32(entries + i * MAP_KEYS_FILE_ENTRY) : 0x7fffffff;

        if( !placed && sq >= mapsquare )
        {
            placed = 1;
            if( key )
            {
                wr_u32(out + 8 + n * MAP_KEYS_FILE_ENTRY, (uint32_t)mapsquare);
                ToriPlatform_MapKeys_Encode(key, out + 8 + n * MAP_KEYS_FILE_ENTRY + 4);
                n++;
            }
            if( sq == mapsquare )
                continue;
        }
        if( i < count )
        {
            memcpy(out + 8 + n * MAP_KEYS_FILE_ENTRY, entries + i * MAP_KEYS_FILE_ENTRY, MAP_KEYS_FILE_ENTRY);
            n++;
        }
    }
    ToriMem_Free(ToriMem_Net(), entries);
    wr_u32(out + 4, (uint32_t)n);

    dir_of_mkdirs(path);
#if defined(_WIN32)
    snprintf(temp, sizeof(temp), "%s.%d.tmp", path, (int)_getpid());
#else
    snprintf(temp, sizeof(temp), "%s.%d.tmp", path, (int)getpid());
#endif
    fp = fopen(temp, "wb");
    ok = fp != NULL;
    if( ok && fwrite(out, 1, 8 + (size_t)n * MAP_KEYS_FILE_ENTRY, fp) != 8 + (size_t)n * MAP_KEYS_FILE_ENTRY )
        ok = 0;
    if( fp && fclose(fp) != 0 )
        ok = 0;
    if( ok )
    {
#if defined(_WIN32)
        ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
        ok = rename(temp, path) == 0;
#endif
    }
    if( !ok )
    {
        remove(temp);
        if( !s_logged )
            fprintf(stderr, "map keys: cannot write %s; a worker will not see the keys learned here\n", path);
        s_logged = 1;
    }
    ToriMem_Free(ToriMem_Net(), out);
    return ok;
}
