#include "xtea_config.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_XTEA_KEYS 10000

struct XteaKey
{
    int archive;
    int group;
    int name_hash;
    char name[32];
    int mapsquare;
    int32_t key[4];
};

static struct XteaKey* xtea_keys = NULL;
static int xtea_key_count = 0;

static void
skip_whitespace(const char** json)
{
    while( **json == ' ' || **json == '\t' || **json == '\n' || **json == '\r' )
        (*json)++;
}

static int
parse_int(const char** json)
{
    int value = 0;
    int sign = 1;

    skip_whitespace(json);
    if( **json == '-' )
    {
        sign = -1;
        (*json)++;
    }

    while( **json >= '0' && **json <= '9' )
    {
        value = value * 10 + (**json - '0');
        (*json)++;
    }

    return value * sign;
}

static void
parse_string(
    const char** json,
    char* out,
    int max_len)
{
    skip_whitespace(json);
    if( **json != '"' )
        return;
    (*json)++;

    int i = 0;
    while( **json && **json != '"' )
    {
        if( i < max_len - 1 )
            out[i++] = **json;
        (*json)++;
    }
    out[i] = '\0';
    if( **json )
        (*json)++;
}

static void
parse_key_array(
    const char** json,
    int32_t* key)
{
    skip_whitespace(json);
    if( **json != '[' )
        return;
    (*json)++;

    for( int i = 0; i < 4; i++ )
    {
        key[i] = (int32_t)parse_int(json);
        skip_whitespace(json);
        if( **json == ',' )
            (*json)++;
    }

    if( **json == ']' )
        (*json)++;
}

static void
parse_xtea_entry(
    const char** json,
    struct XteaKey* key)
{
    skip_whitespace(json);
    if( **json != '{' )
        return;
    (*json)++;

    while( **json && **json != '}' )
    {
        skip_whitespace(json);

        char field[32] = { 0 };
        parse_string(json, field, sizeof(field));
        skip_whitespace(json);
        if( **json == ':' )
            (*json)++;

        if( strcmp(field, "archive") == 0 )
            key->archive = parse_int(json);
        else if( strcmp(field, "group") == 0 )
            key->group = parse_int(json);
        else if( strcmp(field, "name_hash") == 0 )
            key->name_hash = parse_int(json);
        else if( strcmp(field, "name") == 0 )
            parse_string(json, key->name, sizeof(key->name));
        else if( strcmp(field, "mapsquare") == 0 )
            key->mapsquare = parse_int(json);
        else if( strcmp(field, "key") == 0 )
            parse_key_array(json, key->key);

        skip_whitespace(json);
        if( **json == ',' )
            (*json)++;
    }
    if( **json )
        (*json)++;
}

/* The entries of an xteas.json document, parsed into `*out` (RSCACHE_MALLOC'd,
 * the caller's). Returns how many, or -1 when the text is not a key list. */
static int
xtea_parse(
    const char* json,
    struct XteaKey** out)
{
    struct XteaKey* keys;
    int count = 0;
    const char* p = json;

    assert(json);
    assert(out);
    *out = NULL;
    skip_whitespace(&p);
    if( *p != '[' )
        return -1;
    p++;

    keys = RSCACHE_MALLOC(MAX_XTEA_KEYS * sizeof(struct XteaKey));
    assert(keys);
    memset(keys, 0, MAX_XTEA_KEYS * sizeof(struct XteaKey));
    skip_whitespace(&p);
    while( *p && *p != ']' && count < MAX_XTEA_KEYS )
    {
        parse_xtea_entry(&p, &keys[count++]);
        skip_whitespace(&p);
        if( *p == ',' )
            p++;
        skip_whitespace(&p);
    }
    *out = keys;
    return count;
}

/* The whole of `filename`, NUL-terminated (RSCACHE_MALLOC'd), or NULL: no such
 * file. */
static char*
xtea_read_file(const char* filename)
{
    FILE* file;
    long size;
    char* json;

    assert(filename);
    file = fopen(filename, "rb");
    if( !file )
        return NULL;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size < 0 )
        size = 0;
    json = RSCACHE_MALLOC((size_t)size + 1);
    assert(json);
    size = (long)fread(json, 1, (size_t)size, file);
    json[size] = '\0';
    fclose(file);
    return json;
}

int
RSCache_XteaConfigLoadKeys(const char* filename)
{
    char* json = xtea_read_file(filename);
    struct XteaKey* keys = NULL;
    int count;

    if( !json )
        return -1;
    count = xtea_parse(json, &keys);
    RSCACHE_FREE(json);
    if( count < 0 )
        return -1;
    RSCache_XteaConfigCleanupKeys();
    xtea_keys = keys;
    xtea_key_count = count;
    return count;
}

/* ---- a plain table: no process-global state ------------------------------- */

struct RSCache_XteaTable
{
    struct XteaKey* keys;
    int count;
};

static struct RSCache_XteaTable*
xtea_table_from_json(const char* json)
{
    struct RSCache_XteaTable* table;
    struct XteaKey* keys = NULL;
    int count = xtea_parse(json, &keys);

    if( count < 0 )
        return NULL;
    table = RSCACHE_MALLOC(sizeof(*table));
    assert(table);
    table->keys = keys;
    table->count = count;
    return table;
}

struct RSCache_XteaTable*
RSCache_XteaTableLoad(const char* filename)
{
    char* json = xtea_read_file(filename);
    struct RSCache_XteaTable* table;

    if( !json )
        return NULL;
    table = xtea_table_from_json(json);
    RSCACHE_FREE(json);
    return table;
}

struct RSCache_XteaTable*
RSCache_XteaTableParse(const char* json)
{
    assert(json);
    return xtea_table_from_json(json);
}

int
RSCache_XteaTableCount(const struct RSCache_XteaTable* table)
{
    assert(table);
    return table->count;
}

int
RSCache_XteaTableSquareKey(
    const struct RSCache_XteaTable* table,
    int map_x,
    int map_z,
    int32_t out[4])
{
    int const mapsquare = (map_x << 8) | map_z;

    assert(table);
    assert(out);
    for( int i = 0; i < table->count; i++ )
    {
        if( table->keys[i].mapsquare != mapsquare )
            continue;
        memcpy(out, table->keys[i].key, 4 * sizeof(int32_t));
        return 1;
    }
    return 0;
}

int
RSCache_XteaTableEntry(
    const struct RSCache_XteaTable* table,
    int index,
    int* map_x,
    int* map_z,
    int32_t key[4])
{
    assert(table);
    assert(map_x);
    assert(map_z);
    assert(key);
    if( index < 0 || index >= table->count )
        return 0;
    *map_x = (table->keys[index].mapsquare >> 8) & 0xff;
    *map_z = table->keys[index].mapsquare & 0xff;
    memcpy(key, table->keys[index].key, 4 * sizeof(int32_t));
    return 1;
}

void
RSCache_XteaTableFree(struct RSCache_XteaTable* table)
{
    if( !table )
        return;
    RSCACHE_FREE(table->keys);
    RSCACHE_FREE(table);
}

int32_t*
RSCache_XteaConfigFindKey(
    int archive,
    int group)
{
    for( int i = 0; i < xtea_key_count; i++ )
    {
        if( xtea_keys[i].archive == archive && xtea_keys[i].group == group )
            return xtea_keys[i].key;
    }
    return NULL;
}

int
RSCache_XteaConfigKeysForSquare(
    int map_x,
    int map_z,
    struct RSCache_XteaSquareKey* out,
    int max)
{
    int const mapsquare = (map_x << 8) | map_z;
    int n = 0;

    assert(out || max == 0);
    for( int i = 0; i < xtea_key_count && n < max; i++ )
    {
        if( xtea_keys[i].mapsquare != mapsquare )
            continue;
        out[n].group = xtea_keys[i].archive == 5 ? xtea_keys[i].group : -1;
        memcpy(out[n].key, xtea_keys[i].key, sizeof(out[n].key));
        n++;
    }
    return n;
}

void
RSCache_XteaConfigPutSquareKey(
    int map_x,
    int map_z,
    const int32_t key[4])
{
    int mapsquare = (map_x << 8) | map_z;

    assert(key);
    for( int i = 0; i < xtea_key_count; i++ )
    {
        if( xtea_keys[i].mapsquare == mapsquare )
            return;
    }
    if( !xtea_keys )
    {
        xtea_keys = RSCACHE_MALLOC(MAX_XTEA_KEYS * sizeof(struct XteaKey));
        assert(xtea_keys);
        xtea_key_count = 0;
    }
    assert(xtea_key_count < MAX_XTEA_KEYS);
    struct XteaKey* entry = &xtea_keys[xtea_key_count++];
    memset(entry, 0, sizeof(*entry));
    entry->archive = -1;
    entry->group = -1;
    entry->mapsquare = mapsquare;
    memcpy(entry->key, key, sizeof(entry->key));
}

int
RSCache_XteaConfigBindSquare(
    int map_x,
    int map_z,
    int archive,
    int group)
{
    int mapsquare = (map_x << 8) | map_z;

    for( int i = 0; i < xtea_key_count; i++ )
    {
        if( xtea_keys[i].mapsquare == mapsquare )
        {
            xtea_keys[i].archive = archive;
            xtea_keys[i].group = group;
            return 1;
        }
    }
    return 0;
}

void
RSCache_XteaConfigCleanupKeys(void)
{
    if( xtea_keys )
    {
        RSCACHE_FREE(xtea_keys);
        xtea_keys = NULL;
        xtea_key_count = 0;
    }
}
