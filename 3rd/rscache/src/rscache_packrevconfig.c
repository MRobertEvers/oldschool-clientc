#include "rscache_packrevconfig.h"
#include "rscache_nameids.h"
#include "rscache_packline.h"
#include "rscache_alloc.h"

#include "archive.h"
#include "checksum.h"
#include "dat2disk.h"
#include "reference_table.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- small helpers ------------------------------------------------------ */

static char*
pr_strndup(
    const char* text,
    size_t length)
{
    char* copy = RSCACHE_MALLOC(length + 1);

    assert(copy);
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

static char*
pr_strdup(const char* text)
{
    return pr_strndup(text, strlen(text));
}

/* Grow `*array` (of `size`-byte elements) to hold `count + 1`, doubling, and
 * zero the new slot. */
static void*
pr_grow(
    void* array,
    int count,
    int* capacity,
    size_t size)
{
    if( count >= *capacity )
    {
        *capacity = *capacity ? *capacity * 2 : 8;
        array = RSCACHE_REALLOC(array, (size_t)*capacity * size);
        assert(array);
    }
    memset((char*)array + (size_t)count * size, 0, size);
    return array;
}

/* Fill `err` and answer 0, so a failing path is `return pr_fail(...)`. The
 * message carries the file and line so a caller can print it alone. */
static int
pr_fail(
    struct RSCache_PackRevError* err,
    const char* file,
    int line,
    const char* format,
    ...)
{
    char text[1536];
    va_list args;

    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    snprintf(err->file, sizeof(err->file), "%s", file ? file : "");
    err->line = line;
    if( file && line > 0 )
        snprintf(err->message, sizeof(err->message), "%s:%d: %s", file, line, text);
    else if( file )
        snprintf(err->message, sizeof(err->message), "%s: %s", file, text);
    else
        snprintf(err->message, sizeof(err->message), "%s", text);
    return 0;
}

/* One line of `text` at `*at`: [start, end) trimmed, with a `;` comment, a
 * whole-line `#` or `//` comment and a ` //` comment after whitespace removed
 * (cachepack's own `id=name` files carry those: `388=trail_item_group  //
 * cache: param_258`). A name holds no space, so ` //` cannot be part of one.
 * 0 at the end of the text. */
static int
pr_next_line(
    const char* text,
    size_t length,
    size_t* at,
    const char** out_start,
    size_t* out_length,
    int* out_line)
{
    size_t start;
    size_t end;
    size_t stop;

    if( *at >= length )
        return 0;
    start = *at;
    end = start;
    while( end < length && text[end] != '\n' )
        end++;
    *at = end < length ? end + 1 : end;
    (*out_line)++;
    stop = start;
    while( stop < end && text[stop] != ';' &&
           !(stop > start && stop + 1 < end && text[stop] == '/' && text[stop + 1] == '/' &&
             isspace((unsigned char)text[stop - 1])) )
        stop++;
    while( start < stop && isspace((unsigned char)text[start]) )
        start++;
    while( stop > start && isspace((unsigned char)text[stop - 1]) )
        stop--;
    if( stop - start >= 1 && text[start] == '#' )
        stop = start;
    if( stop - start >= 2 && text[start] == '/' && text[start + 1] == '/' )
        stop = start;
    *out_start = text + start;
    *out_length = stop - start;
    return 1;
}

/* An unsigned decimal of the whole of [text, text + length). */
static int
pr_parse_u32(
    const char* text,
    size_t length,
    uint32_t* out)
{
    uint64_t value = 0;

    if( length == 0 || length > 10 )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        if( !isdigit((unsigned char)text[i]) )
            return 0;
        value = value * 10 + (uint64_t)(text[i] - '0');
    }
    if( value > 0xFFFFFFFFull )
        return 0;
    *out = (uint32_t)value;
    return 1;
}

/* `key = value` of a line: both trimmed. 0 when the line has no `=`. */
static int
pr_split(
    const char* line,
    size_t length,
    const char** key,
    size_t* key_length,
    const char** value,
    size_t* value_length)
{
    const char* eq = memchr(line, '=', length);
    const char* end = line + length;

    if( !eq )
        return 0;
    *key = line;
    *key_length = (size_t)(eq - line);
    while( *key_length > 0 && isspace((unsigned char)line[*key_length - 1]) )
        (*key_length)--;
    *value = eq + 1;
    while( *value < end && isspace((unsigned char)**value) )
        (*value)++;
    *value_length = (size_t)(end - *value);
    return 1;
}

static int
pr_key_is(
    const char* key,
    size_t key_length,
    const char* want)
{
    return key_length == strlen(want) && memcmp(key, want, key_length) == 0;
}

/* The next whitespace-separated word of [*cursor, end), or 0 at the end. */
static int
pr_next_word(
    const char** cursor,
    const char* end,
    const char** word,
    size_t* word_length)
{
    while( *cursor < end && isspace((unsigned char)**cursor) )
        (*cursor)++;
    if( *cursor >= end )
        return 0;
    *word = *cursor;
    while( *cursor < end && !isspace((unsigned char)**cursor) )
        (*cursor)++;
    *word_length = (size_t)(*cursor - *word);
    return 1;
}

/* A record or group name: no spaces, no `=` and no `@`, which would make the
 * line mean something else. */
static int
pr_name_ok(
    const char* name,
    size_t length)
{
    if( length == 0 )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        unsigned char c = (unsigned char)name[i];

        if( isspace(c) || c == '=' || c == '@' )
            return 0;
    }
    return 1;
}

/* ---- paths -------------------------------------------------------------- */

static int
pr_path_absolute(const char* path)
{
    return path[0] == '/' || path[0] == '\\' ||
           (isalpha((unsigned char)path[0]) && path[1] == ':');
}

/* The directory part of `path`, "." when it has none. */
static char*
pr_dirname(const char* path)
{
    const char* slash = strrchr(path, '/');
    const char* back = strrchr(path, '\\');

    if( back && (!slash || back > slash) )
        slash = back;
    if( !slash )
        return pr_strdup(".");
    if( slash == path )
        return pr_strdup("/");
    return pr_strndup(path, (size_t)(slash - path));
}

/* `rel` against `dir`, normalised lexically ("a/./b/../c" is "a/c"), so two
 * spellings of one file compare equal. Symlinks are not followed: a cycle
 * through one is still caught, one include later, by the duplicate it makes. */
static char*
pr_resolve(
    const char* dir,
    const char* rel)
{
    size_t dir_length = strlen(dir);
    size_t rel_length = strlen(rel);
    char* joined = RSCACHE_MALLOC(dir_length + rel_length + 2);
    char* out;
    size_t* starts;
    int depth = 0;
    size_t used = 0;
    size_t at = 0;
    int absolute;

    assert(joined);
    if( pr_path_absolute(rel) )
        memcpy(joined, rel, rel_length + 1);
    else
    {
        memcpy(joined, dir, dir_length);
        joined[dir_length] = '/';
        memcpy(joined + dir_length + 1, rel, rel_length + 1);
    }
    for( char* c = joined; *c; c++ )
    {
        if( *c == '\\' )
            *c = '/';
    }
    absolute = joined[0] == '/';
    out = RSCACHE_MALLOC(strlen(joined) + 2);
    starts = RSCACHE_MALLOC((strlen(joined) + 1) * sizeof(*starts));
    assert(out);
    assert(starts);
    if( absolute )
        out[used++] = '/';
    while( joined[at] )
    {
        size_t begin;
        size_t length;

        while( joined[at] == '/' )
            at++;
        begin = at;
        while( joined[at] && joined[at] != '/' )
            at++;
        length = at - begin;
        if( length == 0 || (length == 1 && joined[begin] == '.') )
            continue;
        if( length == 2 && joined[begin] == '.' && joined[begin + 1] == '.' )
        {
            /* Pop a real component; keep a leading ".." of a relative path. */
            if( depth > 0 &&
                !(used - starts[depth - 1] == 2 && out[starts[depth - 1]] == '.' &&
                  out[starts[depth - 1] + 1] == '.') )
            {
                used = starts[--depth];
                if( used > (absolute ? 1u : 0u) )
                    used--; /* the separator before it */
                continue;
            }
            if( absolute )
                continue; /* "/.." is "/" */
        }
        if( used > 0 && out[used - 1] != '/' )
            out[used++] = '/';
        starts[depth++] = used;
        memcpy(out + used, joined + begin, length);
        used += length;
    }
    if( used == 0 )
        out[used++] = '.';
    out[used] = '\0';
    RSCACHE_FREE(starts);
    RSCACHE_FREE(joined);
    return out;
}

/* ---- a string-keyed map, for the namespaces while they are built -------- */

/* A loc table is 64k names and the models index as many groups: a linear
 * duplicate check per line would be quadratic. Keys are borrowed: the
 * record's or group's own name string, which never moves. */
struct pr_map
{
    const char** keys;
    int* values;
    size_t capacity;
    size_t count;
};

static uint64_t
pr_str_hash(const char* text)
{
    uint64_t hash = 0xcbf29ce484222325ull;

    for( ; *text; text++ )
    {
        hash ^= (uint8_t)*text;
        hash *= 0x100000001b3ull;
    }
    return hash;
}

static int
pr_map_get(
    const struct pr_map* map,
    const char* key)
{
    size_t slot;

    if( map->capacity == 0 )
        return -1;
    slot = (size_t)pr_str_hash(key) & (map->capacity - 1);
    while( map->keys[slot] )
    {
        if( strcmp(map->keys[slot], key) == 0 )
            return map->values[slot];
        slot = (slot + 1) & (map->capacity - 1);
    }
    return -1;
}

static void
pr_map_put(
    struct pr_map* map,
    const char* key,
    int value)
{
    size_t slot;

    if( (map->count + 1) * 2 > map->capacity )
    {
        struct pr_map grown;

        grown.capacity = map->capacity ? map->capacity * 2 : 64;
        grown.count = 0;
        grown.keys = RSCACHE_CALLOC(grown.capacity, sizeof(*grown.keys));
        grown.values = RSCACHE_CALLOC(grown.capacity, sizeof(*grown.values));
        assert(grown.keys);
        assert(grown.values);
        for( size_t i = 0; i < map->capacity; i++ )
        {
            if( map->keys[i] )
                pr_map_put(&grown, map->keys[i], map->values[i]);
        }
        RSCACHE_FREE(map->keys);
        RSCACHE_FREE(map->values);
        *map = grown;
    }
    slot = (size_t)pr_str_hash(key) & (map->capacity - 1);
    while( map->keys[slot] )
        slot = (slot + 1) & (map->capacity - 1);
    map->keys[slot] = key;
    map->values[slot] = value;
    map->count++;
}

static void
pr_map_free(struct pr_map* map)
{
    RSCACHE_FREE(map->keys);
    RSCACHE_FREE(map->values);
    memset(map, 0, sizeof(*map));
}

/* ---- sorting without a global ------------------------------------------- */

struct pr_id_slot
{
    uint32_t id;
    int slot;
};

static int
pr_id_slot_cmp(
    const void* a,
    const void* b)
{
    const struct pr_id_slot* x = a;
    const struct pr_id_slot* y = b;

    if( x->id != y->id )
        return x->id < y->id ? -1 : 1;
    return x->slot < y->slot ? -1 : x->slot > y->slot ? 1 : 0;
}

struct pr_name_slot
{
    const char* name;
    int slot;
};

static int
pr_name_slot_cmp(
    const void* a,
    const void* b)
{
    return strcmp(((const struct pr_name_slot*)a)->name, ((const struct pr_name_slot*)b)->name);
}

/* ---- a growing text buffer ---------------------------------------------- */

struct pr_buf
{
    char* data;
    size_t length;
    size_t capacity;
};

static void
pr_buf_printf(
    struct pr_buf* buf,
    const char* format,
    ...)
{
    va_list args;
    int need;

    va_start(args, format);
    need = vsnprintf(NULL, 0, format, args);
    va_end(args);
    assert(need >= 0);
    if( buf->length + (size_t)need + 1 > buf->capacity )
    {
        size_t capacity = buf->capacity ? buf->capacity : 256;

        while( buf->length + (size_t)need + 1 > capacity )
            capacity *= 2;
        buf->data = RSCACHE_REALLOC(buf->data, capacity);
        assert(buf->data);
        buf->capacity = capacity;
    }
    va_start(args, format);
    vsnprintf(buf->data + buf->length, (size_t)need + 1, format, args);
    va_end(args);
    buf->length += (size_t)need;
}

/* ---- a set of ids ------------------------------------------------------- */

/* The ids a namespace has taken: pinned, kept from the state, issued. */
struct pr_idset
{
    uint32_t* slots;
    uint8_t* used;
    size_t capacity;
    size_t count;
};

static int
pr_idset_has(
    const struct pr_idset* set,
    uint32_t id)
{
    size_t slot;

    if( set->capacity == 0 )
        return 0;
    slot = (size_t)(id * 2654435761u) & (set->capacity - 1);
    while( set->used[slot] )
    {
        if( set->slots[slot] == id )
            return 1;
        slot = (slot + 1) & (set->capacity - 1);
    }
    return 0;
}

static void
pr_idset_add(
    struct pr_idset* set,
    uint32_t id)
{
    size_t slot;

    if( pr_idset_has(set, id) )
        return;
    if( (set->count + 1) * 2 > set->capacity )
    {
        struct pr_idset grown;

        grown.capacity = set->capacity ? set->capacity * 2 : 64;
        grown.count = 0;
        grown.slots = RSCACHE_CALLOC(grown.capacity, sizeof(*grown.slots));
        grown.used = RSCACHE_CALLOC(grown.capacity, 1);
        assert(grown.slots);
        assert(grown.used);
        for( size_t i = 0; i < set->capacity; i++ )
        {
            if( set->used[i] )
                pr_idset_add(&grown, set->slots[i]);
        }
        RSCACHE_FREE(set->slots);
        RSCACHE_FREE(set->used);
        *set = grown;
    }
    slot = (size_t)(id * 2654435761u) & (set->capacity - 1);
    while( set->used[slot] )
        slot = (slot + 1) & (set->capacity - 1);
    set->used[slot] = 1;
    set->slots[slot] = id;
    set->count++;
}

static void
pr_idset_free(struct pr_idset* set)
{
    RSCACHE_FREE(set->slots);
    RSCACHE_FREE(set->used);
    memset(set, 0, sizeof(*set));
}

/* ---- freeing ------------------------------------------------------------ */

static void
pr_retired_free(
    struct RSCache_PackRevRetired* retired,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        RSCACHE_FREE(retired[i].name);
        RSCACHE_FREE(retired[i].id_class);
    }
    RSCACHE_FREE(retired);
}

static void
pr_labels_free(
    char** labels,
    int count)
{
    for( int i = 0; i < count; i++ )
        RSCACHE_FREE(labels[i]);
    RSCACHE_FREE(labels);
}

static void
pr_type_free(struct RSCache_PackRevType* type)
{
    if( !type )
        return;
    RSCACHE_FREE(type->name);
    for( int i = 0; i < type->table_count; i++ )
    {
        RSCACHE_FREE(type->tables[i].path);
        for( int e = 0; e < type->tables[i].except_count; e++ )
            RSCACHE_FREE(type->tables[i].excepts[e]);
        RSCACHE_FREE(type->tables[i].excepts);
    }
    RSCACHE_FREE(type->tables);
    for( int i = 0; i < type->record_count; i++ )
        RSCACHE_FREE(type->records[i].name);
    RSCACHE_FREE(type->records);
    RSCACHE_FREE(type->by_name);
    RSCACHE_FREE(type->by_id);
    pr_labels_free(type->class_labels, type->class_count);
    pr_retired_free(type->retired, type->retired_count);
    RSCACHE_FREE(type);
}

static void
pr_index_free(struct RSCache_PackRevIndex* index)
{
    for( int i = 0; i < index->pack_count; i++ )
    {
        RSCACHE_FREE(index->packs[i].path);
        RSCACHE_FREE(index->packs[i].revconfig);
    }
    RSCACHE_FREE(index->packs);
    for( int i = 0; i < index->group_count; i++ )
    {
        RSCACHE_FREE(index->groups[i].name);
        RSCACHE_FREE(index->groups[i].file);
        RSCACHE_FREE(index->groups[i].hashname);
    }
    RSCACHE_FREE(index->groups);
    RSCACHE_FREE(index->by_name);
    RSCACHE_FREE(index->by_id);
    pr_labels_free(index->class_labels, index->class_count);
    pr_retired_free(index->retired, index->retired_count);
}

void
RSCache_PackRevFree(struct RSCache_PackRevConfig* config)
{
    if( !config )
        return;
    RSCACHE_FREE(config->path);
    for( int o = 0; o < config->output_count; o++ )
    {
        RSCACHE_FREE(config->outputs[o].name);
        RSCACHE_FREE(config->outputs[o].revconfig);
    }
    for( int i = 0; i < config->index_count; i++ )
        pr_index_free(&config->indexes[i]);
    RSCACHE_FREE(config->indexes);
    for( int i = 0; i < config->type_count; i++ )
        pr_type_free(config->types[i]);
    RSCACHE_FREE(config->types);
    for( int i = 0; i < config->value_count; i++ )
    {
        RSCACHE_FREE(config->values[i].section);
        RSCACHE_FREE(config->values[i].key);
        RSCACHE_FREE(config->values[i].value);
        RSCACHE_FREE(config->values[i].revconfig);
        RSCACHE_FREE(config->values[i].dir);
    }
    RSCACHE_FREE(config->values);
    for( int i = 0; i < config->file_count; i++ )
        RSCACHE_FREE(config->files[i]);
    RSCACHE_FREE(config->files);
    RSCACHE_FREE(config->orphan_state);
    memset(config, 0, sizeof(*config));
}

/* ---- the load context --------------------------------------------------- */

struct pr_text
{
    char* path;
    char* text;
    size_t length;
};

struct pr_state_entry
{
    char* name;
    uint32_t id;
    char* label;
    int line;
};

struct pr_state_section
{
    /* `[type <name>]` or `[index <id>]`. */
    int is_index;
    char* type;
    uint32_t index;
    int line;
    int entry_count;
    int entry_capacity;
    struct pr_state_entry* entries;
};

struct pr_ctx
{
    struct RSCache_PackRevConfig* config;
    const struct RSCache_PackRevLoadOptions* options;
    struct RSCache_PackRevError* err;

    /* The include chain (cycle check) and every revconfig read (a diamond
     * reaches one twice: it is read once). */
    char** stack;
    int stack_count;
    int stack_capacity;
    char** loaded;
    int loaded_count;
    int loaded_capacity;
    /* Where the revision was first stated, for a disagreement's message. */
    char* revision_file;
    uint32_t have_master;
    /* The client outputs (RSCache_PackRevOutputIsClient): a type table's
     * bare line is in none of them. */
    uint32_t client_outputs;

    int index_capacity;
    int type_capacity;
    int value_capacity;
    int file_capacity;
    /* Parallel to config->indexes and config->types while loading. */
    struct pr_map* group_maps;
    struct pr_map* record_maps;
    struct pr_map type_map;

    struct pr_text* texts;
    int text_count;
    int text_capacity;

    struct pr_state_section* state;
    int state_count;
    int state_capacity;

    /* The first restart reason, and how many there were. */
    struct RSCache_PackRevError restart;
    int restarts;

    /* options->scripts_dir's redirect: the directory `[sources] scripts`
     * states, resolved (NULL until that line is read, or with no redirect). */
    char* scripts_stated;
};

static void
pr_ctx_free(struct pr_ctx* ctx)
{
    for( int i = 0; i < ctx->stack_count; i++ )
        RSCACHE_FREE(ctx->stack[i]);
    RSCACHE_FREE(ctx->stack);
    for( int i = 0; i < ctx->loaded_count; i++ )
        RSCACHE_FREE(ctx->loaded[i]);
    RSCACHE_FREE(ctx->loaded);
    RSCACHE_FREE(ctx->revision_file);
    RSCACHE_FREE(ctx->scripts_stated);
    if( ctx->group_maps )
    {
        for( int i = 0; i < ctx->config->index_count; i++ )
            pr_map_free(&ctx->group_maps[i]);
    }
    RSCACHE_FREE(ctx->group_maps);
    if( ctx->record_maps )
    {
        for( int i = 0; i < ctx->config->type_count; i++ )
            pr_map_free(&ctx->record_maps[i]);
    }
    RSCACHE_FREE(ctx->record_maps);
    pr_map_free(&ctx->type_map);
    for( int i = 0; i < ctx->text_count; i++ )
    {
        RSCACHE_FREE(ctx->texts[i].path);
        RSCACHE_FREE(ctx->texts[i].text);
    }
    RSCACHE_FREE(ctx->texts);
    for( int s = 0; s < ctx->state_count; s++ )
    {
        for( int e = 0; e < ctx->state[s].entry_count; e++ )
        {
            RSCACHE_FREE(ctx->state[s].entries[e].name);
            RSCACHE_FREE(ctx->state[s].entries[e].label);
        }
        RSCACHE_FREE(ctx->state[s].entries);
        RSCACHE_FREE(ctx->state[s].type);
    }
    RSCACHE_FREE(ctx->state);
}

/* Record a reason the build state cannot be honoured. Loading goes on, so a
 * content error found later still wins; the first reason is reported. */
static void
pr_restart(
    struct pr_ctx* ctx,
    const char* file,
    int line,
    const char* format,
    ...)
{
    char text[1536];
    va_list args;

    if( ctx->restarts++ > 0 )
        return;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    pr_fail(&ctx->restart, file, line, "restart needed: %s", text);
}

/* `path` whole, NUL-terminated, into an allocation; NULL when it cannot be
 * read (the caller says which file and who named it). */
static char*
pr_read_file(
    const char* path,
    size_t* out_length)
{
    FILE* file = fopen(path, "rb");
    char* data;
    long size;

    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return NULL;
    }
    data = RSCACHE_MALLOC((size_t)size + 1);
    assert(data);
    if( fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        fclose(file);
        RSCACHE_FREE(data);
        return NULL;
    }
    fclose(file);
    data[size] = '\0';
    *out_length = (size_t)size;
    return data;
}

static void
pr_hash(
    uint64_t* hash,
    const void* data,
    size_t length)
{
    const uint8_t* bytes = data;

    for( size_t i = 0; i < length; i++ )
    {
        *hash ^= bytes[i];
        *hash *= 0x100000001b3ull;
    }
}

/* A file's text, read once per load: the first read enters the hash and the
 * file list. Contents only: where the tree sits does not change the build. */
static const struct pr_text*
pr_text(
    struct pr_ctx* ctx,
    const char* path)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    struct pr_text* text;
    uint8_t length_bytes[8];
    size_t length = 0;
    char* data;

    for( int i = 0; i < ctx->text_count; i++ )
    {
        if( strcmp(ctx->texts[i].path, path) == 0 )
            return &ctx->texts[i];
    }
    data = pr_read_file(path, &length);
    if( !data )
        return NULL;
    ctx->texts = pr_grow(ctx->texts, ctx->text_count, &ctx->text_capacity, sizeof(*ctx->texts));
    text = &ctx->texts[ctx->text_count++];
    text->path = pr_strdup(path);
    text->text = data;
    text->length = length;
    for( int i = 0; i < 8; i++ )
        length_bytes[i] = (uint8_t)((uint64_t)length >> (8 * i));
    pr_hash(&config->hash, length_bytes, sizeof(length_bytes));
    pr_hash(&config->hash, data, length);
    config->files = pr_grow(config->files, config->file_count, &ctx->file_capacity,
                            sizeof(*config->files));
    config->files[config->file_count++] = pr_strdup(path);
    return text;
}

/* ---- the revconfig ------------------------------------------------------ */

/* The index `id`, created when `create` and absent (declaration order). */
static int
pr_index_slot(
    struct pr_ctx* ctx,
    uint32_t id,
    int create)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    int capacity;

    for( int i = 0; i < config->index_count; i++ )
    {
        if( config->indexes[i].id == id )
            return i;
    }
    if( !create )
        return -1;
    capacity = ctx->index_capacity;
    config->indexes = pr_grow(config->indexes, config->index_count, &ctx->index_capacity,
                              sizeof(*config->indexes));
    if( capacity != ctx->index_capacity || !ctx->group_maps )
    {
        ctx->group_maps =
            RSCACHE_REALLOC(ctx->group_maps, (size_t)ctx->index_capacity * sizeof(*ctx->group_maps));
        assert(ctx->group_maps);
    }
    memset(&ctx->group_maps[config->index_count], 0, sizeof(*ctx->group_maps));
    config->indexes[config->index_count].id = id;
    return config->index_count++;
}

/* A section or output name: letters, digits, `_`, `-`, `.`. */
static int
pr_word_ok(
    const char* word,
    size_t length)
{
    if( length == 0 )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        unsigned char c = (unsigned char)word[i];

        if( !(isalnum(c) || c == '_' || c == '-' || c == '.') )
            return 0;
    }
    return 1;
}

static void
pr_carry(
    struct pr_ctx* ctx,
    const char* section,
    size_t section_length,
    const char* key,
    size_t key_length,
    const char* value,
    size_t value_length,
    const char* path,
    const char* dir,
    int line)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    struct RSCache_PackRevValue* carried;

    config->values = pr_grow(config->values, config->value_count, &ctx->value_capacity,
                             sizeof(*config->values));
    carried = &config->values[config->value_count++];
    carried->section = pr_strndup(section, section_length);
    carried->key = pr_strndup(key, key_length);
    carried->value = pr_strndup(value, value_length);
    carried->revconfig = pr_strdup(path);
    carried->dir = pr_strdup(dir);
    carried->line = line;
}

static int pr_load_revconfig(
    struct pr_ctx* ctx,
    const char* path,
    const char* named_by,
    int named_line);

/* Pass 1: a file's includes, before anything of its own, so an included base
 * always comes first in declaration (and so table) order. */
static int
pr_revconfig_includes(
    struct pr_ctx* ctx,
    const char* dir,
    const char* path,
    const char* text,
    size_t length)
{
    int in_pack = 0;
    size_t at = 0;
    int line_no = 0;
    const char* line;
    size_t line_length;

    while( pr_next_line(text, length, &at, &line, &line_length, &line_no) )
    {
        const char* key;
        const char* value;
        size_t key_length;
        size_t value_length;

        if( line_length == 0 )
            continue;
        if( line[0] == '[' )
        {
            in_pack = pr_key_is(line, line_length, "[pack]");
            continue;
        }
        if( in_pack && pr_split(line, line_length, &key, &key_length, &value, &value_length) &&
            pr_key_is(key, key_length, "include") )
        {
            char* rel;
            char* included;
            int ok;

            if( value_length == 0 )
                return pr_fail(ctx->err, path, line_no, "include names no file");
            rel = pr_strndup(value, value_length);
            included = pr_resolve(dir, rel);
            ok = pr_load_revconfig(ctx, included, path, line_no);
            RSCACHE_FREE(rel);
            RSCACHE_FREE(included);
            if( !ok )
                return 0;
        }
    }
    return 1;
}

/* Pass 2: everything else. */
static int
pr_revconfig_lines(
    struct pr_ctx* ctx,
    const char* path,
    const char* dir,
    const char* text,
    size_t length)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    enum
    {
        SECTION_NONE,
        SECTION_PACK,
        SECTION_OUTPUT,
        SECTION_CARRIED
    } section = SECTION_NONE;
    const char* section_name = NULL;
    size_t section_length = 0;
    int output = 0;
    uint32_t opened = 0;
    int stated_revision = 0;
    size_t at = 0;
    int line_no = 0;
    const char* line;
    size_t line_length;

    while( pr_next_line(text, length, &at, &line, &line_length, &line_no) )
    {
        const char* key;
        const char* value;
        size_t key_length;
        size_t value_length;
        uint32_t number;

        if( line_length == 0 )
            continue;
        if( line[0] == '[' )
        {
            const char* inner = line + 1;
            size_t inner_length = line_length >= 2 ? line_length - 2 : 0;

            if( line_length < 2 || line[line_length - 1] != ']' )
                return pr_fail(ctx->err, path, line_no, "unterminated section header");
            if( pr_key_is(line, line_length, "[pack]") )
            {
                section = SECTION_PACK;
                continue;
            }
            /* Retired: a group's name hash is stated on its own line now. */
            if( pr_key_is(line, line_length, "[name_hashes]") )
                return pr_fail(ctx->err, path, line_no,
                               "[name_hashes] is gone: a group's name hash is stated on its "
                               "line in the index's .pack, `<id> = <name> hashname(\"...\")` "
                               "or `<id> = <name> hashcode(N)` (regenerate with "
                               "tools/pack_revconfig_init.py)");
            if( inner_length > 10 && memcmp(inner, "dat2_pack:", 10) == 0 )
            {
                const char* name = inner + 10;
                size_t name_length = inner_length - 10;
                char* copy;

                if( !pr_word_ok(name, name_length) )
                    return pr_fail(ctx->err, path, line_no,
                                   "output name '%.*s': letters, digits, `_`, `-` and `.` only",
                                   (int)name_length, name);
                copy = pr_strndup(name, name_length);
                output = RSCache_PackRevOutputNamed(config, copy);
                if( output < 0 )
                {
                    if( config->output_count == RSCACHE_PACKREV_MAX_OUTPUTS )
                    {
                        RSCACHE_FREE(copy);
                        return pr_fail(ctx->err, path, line_no, "more than %d outputs",
                                       RSCACHE_PACKREV_MAX_OUTPUTS);
                    }
                    output = config->output_count++;
                    config->outputs[output].name = copy;
                    config->outputs[output].revconfig = pr_strdup(path);
                    config->outputs[output].line = line_no;
                }
                else
                    RSCACHE_FREE(copy);
                if( opened & (1u << output) )
                    return pr_fail(ctx->err, path, line_no, "%.*s twice in one file",
                                   (int)line_length, line);
                opened |= 1u << output;
                section = SECTION_OUTPUT;
                continue;
            }
            if( !pr_word_ok(inner, inner_length) )
                return pr_fail(ctx->err, path, line_no, "section name '%.*s'", (int)line_length,
                               line);
            section = SECTION_CARRIED;
            section_name = inner;
            section_length = inner_length;
            continue;
        }
        if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) ||
            key_length == 0 )
            return pr_fail(ctx->err, path, line_no, "want `key = value`, got '%.*s'",
                           (int)line_length, line);
        if( section == SECTION_NONE )
            return pr_fail(ctx->err, path, line_no, "a key before any section");
        if( section == SECTION_CARRIED )
        {
            /* options->scripts_dir: the compiled scripts are read from where
             * the build put them; the stated directory is remembered so the
             * index line naming its scripts.pack follows (below). */
            if( ctx->options->scripts_dir && pr_key_is(section_name, section_length, "sources") &&
                pr_key_is(key, key_length, "scripts") )
            {
                char* rel = pr_strndup(value, value_length);
                RSCACHE_FREE(ctx->scripts_stated);
                ctx->scripts_stated = pr_resolve(dir, rel);
                RSCACHE_FREE(rel);
                value = ctx->options->scripts_dir;
                value_length = strlen(value);
            }
            pr_carry(ctx, section_name, section_length, key, key_length, value, value_length, path,
                     dir, line_no);
            continue;
        }

        if( section == SECTION_PACK )
        {
            if( pr_key_is(key, key_length, "include") )
                continue; /* pass 1 */
            if( pr_key_is(key, key_length, "revision") )
            {
                if( !pr_parse_u32(value, value_length, &number) || number > 0x7FFFFFFFu )
                    return pr_fail(ctx->err, path, line_no, "revision is a number");
                if( ctx->revision_file && config->revision != (int)number )
                    return pr_fail(ctx->err, path, line_no,
                                   "revision %u, but %s says %d: one build is one revision",
                                   number, ctx->revision_file, config->revision);
                if( !ctx->revision_file )
                    ctx->revision_file = pr_strdup(path);
                config->revision = (int)number;
                stated_revision = 1;
            }
            else if( pr_key_is(key, key_length, "epoch") )
            {
                if( !pr_key_is(value, value_length, "dat2") )
                    return pr_fail(ctx->err, path, line_no,
                                   "epoch %.*s: a pack revconfig builds dat2 caches only",
                                   (int)value_length, value);
            }
            else
                pr_carry(ctx, "pack", 4, key, key_length, value, value_length, path, dir,
                         line_no);
            continue;
        }

        /* An output section. */
        if( value_length == 0 )
            return pr_fail(ctx->err, path, line_no, "want `key = value`, got '%.*s'",
                           (int)line_length, line);
        if( pr_key_is(key, key_length, "master_index") )
        {
            if( !pr_parse_u32(value, value_length, &number) || number > 255 )
                return pr_fail(ctx->err, path, line_no, "master_index is 0..255");
            if( (ctx->have_master & (1u << output)) &&
                config->outputs[output].master_index != number )
                return pr_fail(ctx->err, path, line_no,
                               "master_index %u, but an earlier revconfig said %u for %s",
                               number, config->outputs[output].master_index,
                               config->outputs[output].name);
            config->outputs[output].master_index = number;
            ctx->have_master |= 1u << output;
            continue;
        }
        if( !pr_parse_u32(key, key_length, &number) || number > 255 )
            return pr_fail(ctx->err, path, line_no,
                           "an index line is `<0..255> = <pack file>`, got '%.*s'",
                           (int)line_length, line);
        {
            /* The slot first: creating it may move config->indexes. */
            int slot = pr_index_slot(ctx, number, 1);
            struct RSCache_PackRevIndex* index = &config->indexes[slot];
            char* rel = pr_strndup(value, value_length);
            char* resolved = pr_resolve(dir, rel);
            int capacity = index->pack_count; /* exact: packs are few */

            /* A pack file under the stated scripts directory is read from
             * options->scripts_dir (the `[sources] scripts` line comes first
             * in every generated revconfig). */
            if( ctx->scripts_stated )
            {
                size_t const stated_length = strlen(ctx->scripts_stated);
                if( strncmp(resolved, ctx->scripts_stated, stated_length) == 0 &&
                    resolved[stated_length] == '/' )
                {
                    char* moved = pr_resolve(ctx->options->scripts_dir, resolved + stated_length + 1);
                    RSCACHE_FREE(resolved);
                    resolved = moved;
                }
            }

            RSCACHE_FREE(rel);
            for( int i = 0; i < index->pack_count; i++ )
            {
                const struct RSCache_PackRevPack* pack = &index->packs[i];

                if( pack->output == output && strcmp(pack->path, resolved) == 0 )
                {
                    int ok = pr_fail(ctx->err, path, line_no,
                                     "%s is already index %u's pack in %s (%s line %d)", resolved,
                                     number, config->outputs[output].name, pack->revconfig,
                                     pack->line);

                    RSCACHE_FREE(resolved);
                    return ok;
                }
            }
            index->packs = pr_grow(index->packs, index->pack_count, &capacity,
                                   sizeof(*index->packs));
            index->packs[index->pack_count].path = resolved;
            index->packs[index->pack_count].output = output;
            index->packs[index->pack_count].revconfig = pr_strdup(path);
            index->packs[index->pack_count].line = line_no;
            index->pack_count++;
            index->outputs |= 1u << output;
        }
    }
    if( !stated_revision )
        return pr_fail(ctx->err, path, 0, "[pack] states no revision");
    return 1;
}

static int
pr_load_revconfig(
    struct pr_ctx* ctx,
    const char* path,
    const char* named_by,
    int named_line)
{
    const struct pr_text* text;
    char* dir;
    int ok;

    for( int i = 0; i < ctx->stack_count; i++ )
    {
        if( strcmp(ctx->stack[i], path) == 0 )
        {
            char chain[1024];
            size_t used = 0;

            chain[0] = '\0';
            for( int j = i; j < ctx->stack_count && used < sizeof(chain); j++ )
                used += (size_t)snprintf(chain + used, sizeof(chain) - used, "%s -> ",
                                         ctx->stack[j]);
            return pr_fail(ctx->err, named_by, named_line, "include cycle: %s%s", chain, path);
        }
    }
    /* A diamond (two includes of one base) reaches a file twice: its indexes
     * and tables are added once, not twice. */
    for( int i = 0; i < ctx->loaded_count; i++ )
    {
        if( strcmp(ctx->loaded[i], path) == 0 )
            return 1;
    }
    text = pr_text(ctx, path);
    if( !text )
    {
        if( named_by )
            return pr_fail(ctx->err, named_by, named_line, "cannot read include %s (%s)", path,
                           strerror(errno));
        return pr_fail(ctx->err, path, 0, "cannot read it (%s)", strerror(errno));
    }
    ctx->loaded = pr_grow(ctx->loaded, ctx->loaded_count, &ctx->loaded_capacity,
                          sizeof(*ctx->loaded));
    ctx->loaded[ctx->loaded_count++] = pr_strdup(path);
    ctx->stack = pr_grow(ctx->stack, ctx->stack_count, &ctx->stack_capacity, sizeof(*ctx->stack));
    ctx->stack[ctx->stack_count++] = pr_strdup(path);

    dir = pr_dirname(path);
    /* `text` points into ctx->texts, which an include may move: copy what is
     * needed of it first. */
    {
        char* own = pr_strndup(text->text, text->length);
        size_t own_length = text->length;

        ok = pr_revconfig_includes(ctx, dir, path, own, own_length) &&
             pr_revconfig_lines(ctx, path, dir, own, own_length);
        RSCACHE_FREE(own);
    }
    RSCACHE_FREE(dir);

    RSCACHE_FREE(ctx->stack[--ctx->stack_count]);
    return ok;
}

/* ---- pack files --------------------------------------------------------- */

static void
pr_excepts_free(
    char** excepts,
    int count)
{
    for( int i = 0; i < count; i++ )
        RSCACHE_FREE(excepts[i]);
    RSCACHE_FREE(excepts);
}

/* Two listings of one table name the same except() set, in any order. */
static int
pr_excepts_same(
    char* const* a,
    int a_count,
    char* const* b,
    int b_count)
{
    if( a_count != b_count )
        return 0;
    for( int i = 0; i < a_count; i++ )
    {
        int found = 0;

        for( int j = 0; j < b_count && !found; j++ )
            found = strcmp(a[i], b[j]) == 0;
        if( !found )
            return 0;
    }
    return 1;
}

/* Takes `path` and `excepts` (`except_count` names) whatever it returns. */
static int
pr_table_add(
    struct pr_ctx* ctx,
    struct RSCache_PackRevType* type,
    char* path,
    char** excepts,
    int except_count,
    int output,
    const char* pack,
    int line)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    int capacity = type->table_count;

    for( int t = 0; t < config->type_count; t++ )
    {
        struct RSCache_PackRevType* other = config->types[t];

        for( int i = 0; i < other->table_count; i++ )
        {
            struct RSCache_PackRevTable* table = &other->tables[i];
            int ok;

            if( strcmp(table->path, path) != 0 )
                continue;
            if( other != type )
            {
                ok = pr_fail(ctx->err, pack, line,
                             "%s is already a table of type %s (%s line %d): a table belongs "
                             "to one type",
                             path, other->name, table->pack, table->pack_line);
                RSCACHE_FREE(path);
                pr_excepts_free(excepts, except_count);
                return ok;
            }
            if( !pr_excepts_same(table->excepts, table->except_count, excepts, except_count) )
            {
                ok = pr_fail(ctx->err, pack, line,
                             "%s takes different except() names here than in %s line %d: "
                             "every listing of a table names the same ones",
                             path, table->pack, table->pack_line);
                RSCACHE_FREE(path);
                pr_excepts_free(excepts, except_count);
                return ok;
            }
            if( table->outputs & (1u << output) )
            {
                ok = pr_fail(ctx->err, pack, line,
                             "%s is listed twice for type %s in %s (first %s line %d)", path,
                             type->name, config->outputs[output].name, table->pack,
                             table->pack_line);
                RSCACHE_FREE(path);
                pr_excepts_free(excepts, except_count);
                return ok;
            }
            table->outputs |= 1u << output;
            RSCACHE_FREE(path);
            pr_excepts_free(excepts, except_count);
            return 1;
        }
    }
    type->tables = pr_grow(type->tables, type->table_count, &capacity, sizeof(*type->tables));
    type->tables[type->table_count].path = path;
    type->tables[type->table_count].outputs = 1u << output;
    type->tables[type->table_count].pack = pack;
    type->tables[type->table_count].pack_line = line;
    type->tables[type->table_count].excepts = excepts;
    type->tables[type->table_count].except_count = except_count;
    type->table_count++;
    return 1;
}

static int
pr_pack_line(
    struct pr_ctx* ctx,
    int index_slot,
    int output,
    const char* pack,
    const char* pack_dir,
    const char* line,
    size_t line_length,
    int line_no)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    struct RSCache_PackRevIndex* index = &config->indexes[index_slot];
    struct pr_map* groups = &ctx->group_maps[index_slot];
    /* Outside quotes: a hashname("...") may hold an `@`. */
    const char* at_sign = packline_find_unquoted(line, line_length, "@");
    size_t left_length = at_sign ? (size_t)(at_sign - line) : line_length;
    const char* key;
    const char* value;
    size_t key_length;
    size_t value_length;
    const char* name = line;
    size_t name_length;
    uint32_t id = 0;
    int pinned = 0;
    struct RSCache_PackRevGroup* group;
    char* name_copy;
    char* file = NULL;
    enum RSCache_PackLineHash hash = RSCACHE_PACKLINE_HASH_ABSENT;
    char* hashname = NULL;
    int32_t hashcode = 0;
    int slot;

    while( left_length > 0 && isspace((unsigned char)line[left_length - 1]) )
        left_length--;
    /* The fields after the name, the grammar a tree's pack line has
     * (rscache_packline.h): `hashname("...")` / `hashcode(N)`, then
     * `file("<path>")` last. */
    if( !at_sign )
    {
        struct RSCache_PackLineFields fields;
        enum RSCache_PackLineError error = RSCache_PackLineParse(line, left_length, &fields);

        if( error != RSCACHE_PACKLINE_OK )
            return pr_fail(ctx->err, pack, line_no, "%s: '%.*s'", RSCache_PackLineErrorText(error),
                           (int)line_length, line);
        if( fields.file )
            file = pr_strndup(fields.file, fields.file_length);
        hash = fields.hash;
        hashcode = fields.hashcode;
        if( fields.hash == RSCACHE_PACKLINE_HASH_NAME )
        {
            hashname = RSCACHE_MALLOC(fields.hashname_length + 1);
            assert(hashname);
            RSCache_PackLineUnescape(fields.hashname, fields.hashname_length, hashname);
        }
        left_length = fields.name_length;
    }
    name_length = left_length;
    if( pr_split(line, left_length, &key, &key_length, &value, &value_length) )
    {
        if( !pr_parse_u32(key, key_length, &id) )
        {
            RSCACHE_FREE(file);
            RSCACHE_FREE(hashname);
            return pr_fail(ctx->err, pack, line_no,
                           "want `<group> = <name>` or `<name>`, got '%.*s'", (int)line_length,
                           line);
        }
        pinned = 1;
        name = value;
        name_length = value_length;
    }
    if( !pr_name_ok(name, name_length) )
    {
        RSCACHE_FREE(file);
        RSCACHE_FREE(hashname);
        return pr_fail(ctx->err, pack, line_no,
                       "'%.*s' is not a group name (no spaces, `=` or `@`)", (int)name_length,
                       name);
    }

    name_copy = pr_strndup(name, name_length);
    slot = pr_map_get(groups, name_copy);
    if( slot >= 0 )
    {
        group = &index->groups[slot];
        RSCACHE_FREE(name_copy);
        if( (group->file == NULL) != (file == NULL) ||
            (file && strcmp(group->file, file) != 0) )
        {
            int failed = pr_fail(ctx->err, pack, line_no,
                                 "%s names its files as %s here but as %s in %s line %d",
                                 group->name, file ? file : "its name",
                                 group->file ? group->file : "its name", group->pack,
                                 group->line);
            RSCACHE_FREE(file);
            RSCACHE_FREE(hashname);
            return failed;
        }
        RSCACHE_FREE(file);
        file = NULL;
        if( !at_sign &&
            (group->hash != hash ||
             (hash == RSCACHE_PACKLINE_HASH_NAME && strcmp(group->hashname, hashname) != 0) ||
             (hash == RSCACHE_PACKLINE_HASH_CODE && group->hashcode != hashcode)) )
        {
            int failed = pr_fail(ctx->err, pack, line_no,
                                 "%s states another name hash here than in %s line %d (a "
                                 "group's hashname/hashcode is one value)",
                                 group->name, group->pack, group->line);
            RSCACHE_FREE(hashname);
            return failed;
        }
        RSCACHE_FREE(hashname);
        hashname = NULL;
        if( (group->type != NULL) != (at_sign != NULL) )
            return pr_fail(ctx->err, pack, line_no, "%s has %s here but %s in %s line %d",
                           group->name, at_sign ? "tables" : "no tables",
                           at_sign ? "none" : "tables", group->pack, group->line);
        if( !at_sign && (group->outputs & (1u << output)) )
            return pr_fail(ctx->err, pack, line_no,
                           "group %s is already in %s's index %u (%s line %d)", group->name,
                           config->outputs[output].name, index->id, group->pack, group->line);
        if( pinned && group->pinned && group->id != id )
            return pr_fail(ctx->err, pack, line_no,
                           "group %s is pinned at %u here and at %u in %s line %d", group->name,
                           id, group->id, group->pack, group->line);
        if( pinned && !group->pinned )
        {
            group->pinned = 1;
            group->id = id;
        }
    }
    else
    {
        int capacity = index->group_count;

        /* pr_grow doubles from `capacity`; keep it at a power of two so the
         * array is not reallocated on every line of a 60k-group pack. */
        if( capacity > 0 && (capacity & (capacity - 1)) != 0 )
        {
            while( capacity & (capacity - 1) )
                capacity &= capacity - 1;
            capacity <<= 1;
        }
        index->groups = pr_grow(index->groups, index->group_count, &capacity,
                                sizeof(*index->groups));
        slot = index->group_count++;
        group = &index->groups[slot];
        group->name = name_copy;
        group->file = file;
        file = NULL;
        group->hash = hash;
        group->hashname = hashname;
        group->hashcode = hashcode;
        hashname = NULL;
        group->id = id;
        group->pinned = (uint8_t)pinned;
        group->id_class = -1;
        group->pack = pack;
        group->line = line_no;
        pr_map_put(groups, group->name, slot);
        if( at_sign )
        {
            int other = pr_map_get(&ctx->type_map, group->name);
            struct RSCache_PackRevType* type;
            int map_capacity = ctx->type_capacity;

            if( other >= 0 )
                return pr_fail(ctx->err, pack, line_no,
                               "type %s is already a group of index %u: a type name is one "
                               "namespace",
                               group->name, config->types[other]->index);
            type = RSCACHE_CALLOC(1, sizeof(*type));
            assert(type);
            type->name = pr_strdup(group->name);
            type->index = index->id;
            config->types = pr_grow(config->types, config->type_count, &ctx->type_capacity,
                                    sizeof(*config->types));
            if( map_capacity != ctx->type_capacity || !ctx->record_maps )
            {
                ctx->record_maps = RSCACHE_REALLOC(
                    ctx->record_maps, (size_t)ctx->type_capacity * sizeof(*ctx->record_maps));
                assert(ctx->record_maps);
            }
            memset(&ctx->record_maps[config->type_count], 0, sizeof(*ctx->record_maps));
            config->types[config->type_count] = type;
            pr_map_put(&ctx->type_map, type->name, config->type_count);
            config->type_count++;
            group->type = type;
        }
    }
    group->outputs |= 1u << output;

    if( at_sign )
    {
        const char* cursor = at_sign + 1;
        const char* end = line + line_length;
        const char* word;
        size_t word_length;
        int tables = 0;

        char* table = NULL;
        char** excepts = NULL;
        int except_count = 0;
        int except_capacity = 0;

        /* `<table> except("<name>")...`: the except() fields after a table
         * take those names out of it, for a later table to state. */
        while( pr_next_word(&cursor, end, &word, &word_length) )
        {
            if( word_length >= 8 && memcmp(word, "except(", 7) == 0 )
            {
                const char* name = word + 8;
                size_t name_length = word_length - 10;

                if( word_length < 11 || word[7] != '"' || word[word_length - 2] != '"' ||
                    word[word_length - 1] != ')' || !pr_name_ok(name, name_length) ||
                    memchr(name, '"', name_length) )
                {
                    pr_excepts_free(excepts, except_count);
                    RSCACHE_FREE(table);
                    return pr_fail(ctx->err, pack, line_no,
                                   "want except(\"<name>\") after a table, got '%.*s'",
                                   (int)word_length, word);
                }
                if( !table )
                    return pr_fail(ctx->err, pack, line_no,
                                   "except(\"%.*s\") follows no table: it goes after the "
                                   "table it takes the name out of",
                                   (int)name_length, name);
                for( int e = 0; e < except_count; e++ )
                {
                    if( strlen(excepts[e]) == name_length &&
                        memcmp(excepts[e], name, name_length) == 0 )
                    {
                        pr_excepts_free(excepts, except_count);
                        RSCACHE_FREE(table);
                        return pr_fail(ctx->err, pack, line_no,
                                       "except(\"%.*s\") is named twice for one table",
                                       (int)name_length, name);
                    }
                }
                excepts = pr_grow(excepts, except_count, &except_capacity, sizeof(*excepts));
                excepts[except_count++] = pr_strndup(name, name_length);
                continue;
            }
            if( table && !pr_table_add(ctx, group->type, table, excepts, except_count, output,
                                       pack, line_no) )
                return 0;
            excepts = NULL;
            except_count = 0;
            except_capacity = 0;
            {
                char* rel = pr_strndup(word, word_length);

                table = pr_resolve(pack_dir, rel);
                RSCACHE_FREE(rel);
            }
            tables++;
        }
        if( table && !pr_table_add(ctx, group->type, table, excepts, except_count, output, pack,
                                   line_no) )
            return 0;
        if( tables == 0 )
            return pr_fail(ctx->err, pack, line_no, "`@` names no table");
    }
    return 1;
}

/* Every pack file, outputs in ordinal order, each in declaration order: that
 * walk is "table order" and the groups' declaration order. */
static int
pr_read_packs(struct pr_ctx* ctx)
{
    struct RSCache_PackRevConfig* config = ctx->config;

    for( int o = 0; o < config->output_count; o++ )
    {
        for( int i = 0; i < config->index_count; i++ )
        {
            for( int p = 0; p < config->indexes[i].pack_count; p++ )
            {
                const struct RSCache_PackRevPack* pack = &config->indexes[i].packs[p];
                const struct pr_text* text;
                char* dir;
                size_t at = 0;
                int line_no = 0;
                const char* line;
                size_t line_length;
                int ok = 1;

                if( pack->output != o )
                    continue;
                text = pr_text(ctx, pack->path);
                if( !text )
                    return pr_fail(ctx->err, pack->revconfig, pack->line,
                                   "cannot read %s (index %u of %s)", pack->path,
                                   config->indexes[i].id, config->outputs[o].name);
                dir = pr_dirname(pack->path);
                while( ok && pr_next_line(text->text, text->length, &at, &line, &line_length,
                                          &line_no) )
                {
                    if( line_length > 0 )
                        ok = pr_pack_line(ctx, i, o, pack->path, dir, line, line_length,
                                          line_no);
                }
                RSCACHE_FREE(dir);
                if( !ok )
                    return 0;
            }
        }
    }
    return 1;
}

/* ---- name tables -------------------------------------------------------- */

/* Whether a table's text has a line `<name>` or `<id>=<name>`. */
static int
pr_table_holds(
    const struct pr_text* text,
    const char* want)
{
    size_t at = 0;
    int line_no = 0;
    const char* line;
    size_t line_length;
    size_t want_length = strlen(want);

    while( pr_next_line(text->text, text->length, &at, &line, &line_length, &line_no) )
    {
        const char* key;
        const char* value;
        size_t key_length;
        size_t value_length;
        const char* name = line;
        size_t name_length = line_length;

        if( pr_split(line, line_length, &key, &key_length, &value, &value_length) )
        {
            name = value;
            name_length = value_length;
        }
        if( name_length == want_length && memcmp(name, want, want_length) == 0 )
            return 1;
    }
    return 0;
}

static int
pr_read_tables(
    struct pr_ctx* ctx,
    int type_slot)
{
    struct RSCache_PackRevType* type = ctx->config->types[type_slot];
    struct pr_map* names = &ctx->record_maps[type_slot];
    int capacity = 0;
    /* The type's bare lines so far, in table order then line order. */
    uint32_t bare = 0;

    for( int t = 0; t < type->table_count; t++ )
    {
        const struct RSCache_PackRevTable* table = &type->tables[t];
        const struct pr_text* text = pr_text(ctx, table->path);
        size_t at = 0;
        int line_no = 0;
        const char* line;
        size_t line_length;

        if( !text )
            return pr_fail(ctx->err, table->pack, table->pack_line,
                           "cannot read %s (a table of type %s)", table->path, type->name);
        while( pr_next_line(text->text, text->length, &at, &line, &line_length, &line_no) )
        {
            const char* key;
            const char* value;
            size_t key_length;
            size_t value_length;
            const char* name = line;
            size_t name_length = line_length;
            struct RSCache_PackRevRecord* record;
            uint32_t id = 0;
            int pinned = 0;
            char* name_copy;
            int other;

            if( line_length == 0 )
                continue;
            if( pr_split(line, line_length, &key, &key_length, &value, &value_length) )
            {
                if( !pr_parse_u32(key, key_length, &id) )
                    return pr_fail(ctx->err, table->path, line_no,
                                   "want `<id>=<name>` or `<name>`, got '%.*s'",
                                   (int)line_length, line);
                pinned = 1;
                name = value;
                name_length = value_length;
            }
            if( !pr_name_ok(name, name_length) )
                return pr_fail(ctx->err, table->path, line_no,
                               "'%.*s' is not a name (no spaces, `=` or `@`)", (int)name_length,
                               name);
            {
                int excepted = -1;

                for( int e = 0; e < table->except_count && excepted < 0; e++ )
                {
                    if( strlen(table->excepts[e]) == name_length &&
                        memcmp(table->excepts[e], name, name_length) == 0 )
                        excepted = e;
                }
                if( excepted >= 0 )
                    continue;
            }
            name_copy = pr_strndup(name, name_length);
            other = pr_map_get(names, name_copy);
            if( other >= 0 )
            {
                const struct RSCache_PackRevRecord* first = &type->records[other];
                int ok = pr_fail(ctx->err, table->path, line_no,
                                 "'%s' is already in %s line %d: a type's tables are one "
                                 "namespace (to state it here instead, put except(\"%s\") "
                                 "after %s on %s line %d)",
                                 name_copy, type->tables[first->table].path, first->line,
                                 name_copy, type->tables[first->table].path,
                                 type->tables[first->table].pack,
                                 type->tables[first->table].pack_line);

                RSCACHE_FREE(name_copy);
                return ok;
            }
            type->records = pr_grow(type->records, type->record_count, &capacity,
                                    sizeof(*type->records));
            record = &type->records[type->record_count];
            record->name = name_copy;
            record->id = id;
            record->pinned = (uint8_t)pinned;
            record->numbered = 0;
            record->id_class = -1;
            record->outputs = table->outputs;
            if( !pinned && RSCache_NameIdsMustPin(type->name) )
            {
                record->name = NULL;
                RSCACHE_FREE(name_copy);
                return pr_fail(ctx->err, table->path, line_no,
                               "a bare %s line: every %s record ships in the world's client, "
                               "so its table pins it (`id=name`)",
                               type->name, type->name);
            }
            if( !pinned )
            {
                /* A world's id table numbers its bare lines itself
                 * (rscache_nameids.h): the same id every reader gives the
                 * name, whatever an earlier build issued. */
                record->id = RSCACHE_SERVER_ONLY_BAND + bare++;
                record->pinned = 1;
                record->numbered = 1;
                record->outputs = table->outputs & ~ctx->client_outputs;
            }
            record->table = t;
            record->line = line_no;
            pr_map_put(names, record->name, type->record_count);
            type->record_count++;
        }
        for( int e = 0; e < table->except_count; e++ )
        {
            if( !pr_table_holds(text, table->excepts[e]) )
                return pr_fail(ctx->err, table->pack, table->pack_line,
                               "except(\"%s\"): %s holds no record of that name",
                               table->excepts[e], table->path);
        }
    }
    return 1;
}

/* ---- build state -------------------------------------------------------- */

#define PR_STATE_FILE "build state"

/* A class label: letters, digits, `_` and `-`. */
static int
pr_label_ok(
    const char* label,
    size_t length)
{
    if( length == 0 )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        unsigned char c = (unsigned char)label[i];

        if( !(isalnum(c) || c == '_' || c == '-') )
            return 0;
    }
    return 1;
}

static int
pr_parse_state(struct pr_ctx* ctx)
{
    const char* text = ctx->options->state;
    size_t length = ctx->options->state_length;
    struct pr_state_section* section = NULL;
    size_t at = 0;
    int line_no = 0;
    const char* line;
    size_t line_length;

    while( pr_next_line(text, length, &at, &line, &line_length, &line_no) )
    {
        const char* key;
        const char* value;
        size_t key_length;
        size_t value_length;
        const char* cursor;
        const char* end;
        const char* id_word;
        size_t id_length;
        const char* label;
        size_t label_length;
        const char* extra;
        size_t extra_length;
        uint32_t id;

        if( line_length == 0 )
            continue;
        if( line[0] == '[' )
        {
            const char* inner = line + 1;
            size_t inner_length = line_length >= 2 ? line_length - 2 : 0;

            if( line_length < 2 || line[line_length - 1] != ']' )
                return pr_fail(ctx->err, PR_STATE_FILE, line_no, "unterminated section header");
            ctx->state = pr_grow(ctx->state, ctx->state_count, &ctx->state_capacity,
                                 sizeof(*ctx->state));
            section = &ctx->state[ctx->state_count++];
            section->line = line_no;
            if( inner_length > 5 && memcmp(inner, "type ", 5) == 0 &&
                pr_name_ok(inner + 5, inner_length - 5) )
                section->type = pr_strndup(inner + 5, inner_length - 5);
            else if( inner_length > 6 && memcmp(inner, "index ", 6) == 0 &&
                     pr_parse_u32(inner + 6, inner_length - 6, &id) && id <= 255 )
            {
                section->is_index = 1;
                section->index = id;
            }
            else
                return pr_fail(ctx->err, PR_STATE_FILE, line_no,
                               "want [type <name>] or [index <0..255>], got '%.*s'",
                               (int)line_length, line);
            for( int s = 0; s < ctx->state_count - 1; s++ )
            {
                const struct pr_state_section* other = &ctx->state[s];

                if( other->is_index == section->is_index &&
                    (section->is_index ? other->index == section->index
                                       : strcmp(other->type, section->type) == 0) )
                    return pr_fail(ctx->err, PR_STATE_FILE, line_no,
                                   "section twice (first line %d)", other->line);
            }
            continue;
        }
        if( !section )
            return pr_fail(ctx->err, PR_STATE_FILE, line_no, "an entry before any section");
        /* `<name>=<id> <class>` */
        if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) ||
            !pr_name_ok(key, key_length) )
            return pr_fail(ctx->err, PR_STATE_FILE, line_no,
                           "want `<name>=<id> <class>`, got '%.*s'", (int)line_length, line);
        cursor = value;
        end = value + value_length;
        if( !pr_next_word(&cursor, end, &id_word, &id_length) ||
            !pr_parse_u32(id_word, id_length, &id) ||
            !pr_next_word(&cursor, end, &label, &label_length) ||
            !pr_label_ok(label, label_length) || pr_next_word(&cursor, end, &extra, &extra_length) )
            return pr_fail(ctx->err, PR_STATE_FILE, line_no,
                           "want `<name>=<id> <class>`, got '%.*s'", (int)line_length, line);
        for( int e = 0; e < section->entry_count; e++ )
        {
            const struct pr_state_entry* other = &section->entries[e];

            if( other->id == id || (strlen(other->name) == key_length &&
                                    memcmp(other->name, key, key_length) == 0) )
                return pr_fail(ctx->err, PR_STATE_FILE, line_no,
                               "'%.*s=%u' repeats a name or an id of line %d", (int)key_length,
                               key, id, other->line);
        }
        section->entries = pr_grow(section->entries, section->entry_count,
                                   &section->entry_capacity, sizeof(*section->entries));
        section->entries[section->entry_count].name = pr_strndup(key, key_length);
        section->entries[section->entry_count].id = id;
        section->entries[section->entry_count].label = pr_strndup(label, label_length);
        section->entries[section->entry_count].line = line_no;
        section->entry_count++;
    }
    return 1;
}

static struct pr_state_section*
pr_state_find(
    struct pr_ctx* ctx,
    int is_index,
    const char* type,
    uint32_t index)
{
    for( int s = 0; s < ctx->state_count; s++ )
    {
        struct pr_state_section* section = &ctx->state[s];

        if( section->is_index != is_index )
            continue;
        if( is_index ? section->index == index : strcmp(section->type, type) == 0 )
            return section;
    }
    return NULL;
}

/* ---- id assignment ------------------------------------------------------ */

/* One name of a namespace, records and groups alike. */
struct pr_item
{
    const char* name;
    uint32_t id;
    int pinned;
    int id_class;
    const char* file;
    int line;
};

/* The slot of the pinned entry holding `id` in a sorted pin list, or -1. */
static int
pr_pinned_slot(
    const struct pr_id_slot* pins,
    int count,
    uint32_t id)
{
    int lo = 0;
    int hi = count - 1;

    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;

        if( pins[mid].id == id )
            return pins[mid].slot;
        if( pins[mid].id < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

static int
pr_class_of_label(
    const struct RSCache_PackRevIdClass* classes,
    int class_count,
    const char* label)
{
    for( int c = 0; c < class_count; c++ )
    {
        if( strcmp(classes[c].label, label) == 0 )
            return c;
    }
    return -1;
}

/*
 * Give every unpinned item of one namespace an id. `what` names the namespace
 * in messages ("type npc", "index 7"). Items keep their order: table order then
 * line order, which is the order a class issues in. Retired state entries are
 * appended to `*retired`.
 */
static int
pr_assign(
    struct pr_ctx* ctx,
    const char* what,
    struct pr_item* items,
    int count,
    const struct RSCache_PackRevIdClass* classes,
    int class_count,
    const struct pr_state_section* state,
    struct RSCache_PackRevRetired** retired,
    int* retired_count)
{
    struct pr_id_slot* pins = RSCACHE_MALLOC(((size_t)count + 1) * sizeof(*pins));
    uint8_t* assigned = RSCACHE_CALLOC((size_t)count + 1, 1);
    struct pr_idset taken = { NULL, NULL, 0, 0 };
    struct pr_map names = { NULL, NULL, 0, 0 };
    int pin_count = 0;
    int retired_capacity = 0;
    int ok = 1;

    assert(pins);
    assert(assigned);
    for( int i = 0; i < count; i++ )
    {
        pr_map_put(&names, items[i].name, i);
        if( !items[i].pinned )
            continue;
        pins[pin_count].id = items[i].id;
        pins[pin_count].slot = i;
        pin_count++;
        pr_idset_add(&taken, items[i].id);
    }
    if( pin_count > 1 )
        qsort(pins, (size_t)pin_count, sizeof(*pins), pr_id_slot_cmp);
    for( int p = 1; p < pin_count && ok; p++ )
    {
        if( pins[p].id == pins[p - 1].id )
        {
            const struct pr_item* a = &items[pins[p - 1].slot];
            const struct pr_item* b = &items[pins[p].slot];

            ok = pr_fail(ctx->err, b->file, b->line,
                         "id %u of %s is pinned twice: '%s' here and '%s' (%s line %d)", b->id,
                         what, b->name, a->name, a->file, a->line);
        }
    }

    /* The state: every name keeps the id an earlier build gave it. */
    for( int e = 0; ok && state && e < state->entry_count; e++ )
    {
        const struct pr_state_entry* entry = &state->entries[e];
        int slot = pr_map_get(&names, entry->name);
        int stored_class = pr_class_of_label(classes, class_count, entry->label);
        struct pr_item* item;
        int holder;

        if( slot < 0 )
        {
            *retired = pr_grow(*retired, *retired_count, &retired_capacity, sizeof(**retired));
            (*retired)[*retired_count].name = pr_strdup(entry->name);
            (*retired)[*retired_count].id = entry->id;
            (*retired)[*retired_count].id_class = pr_strdup(entry->label);
            (*retired_count)++;
            continue;
        }
        item = &items[slot];
        if( item->pinned )
        {
            if( item->id != entry->id )
                pr_restart(ctx, item->file, item->line,
                           "%s '%s' was given id %u by an earlier build and is now pinned at %u",
                           what, item->name, entry->id, item->id);
            continue;
        }
        if( stored_class != item->id_class )
        {
            pr_restart(ctx, item->file, item->line,
                       "%s '%s' moved from class %s to class %s since the build that gave it "
                       "id %u",
                       what, item->name, entry->label, classes[item->id_class].label, entry->id);
            continue;
        }
        if( entry->id < classes[stored_class].base || entry->id > classes[stored_class].limit )
        {
            pr_restart(ctx, item->file, item->line,
                       "%s '%s' had id %u from an earlier build, outside class %s now "
                       "(%u..%u)",
                       what, item->name, entry->id, entry->label, classes[stored_class].base,
                       classes[stored_class].limit);
            continue;
        }
        holder = pr_pinned_slot(pins, pin_count, entry->id);
        if( holder >= 0 )
        {
            pr_restart(ctx, item->file, item->line,
                       "%s '%s' had id %u from an earlier build; '%s' is now pinned there", what,
                       item->name, entry->id, items[holder].name);
            continue;
        }
        item->id = entry->id;
        assigned[slot] = 1;
        pr_idset_add(&taken, entry->id);
    }

    /* Each class in turn, in table then line order. A new id follows every id
     * the state ever handed out inside the class's range, so a retired id is
     * never reissued, and skips every id already taken. */
    for( int c = 0; ok && c < class_count; c++ )
    {
        const struct RSCache_PackRevIdClass* cls = &classes[c];
        int64_t floor = (int64_t)cls->base - 1;
        uint64_t next;
        int members = 0;

        if( cls->after_pinned )
        {
            for( int p = 0; p < pin_count; p++ )
            {
                if( pins[p].id >= cls->base && pins[p].id <= cls->limit &&
                    (int64_t)pins[p].id > floor )
                    floor = pins[p].id;
            }
        }
        for( int e = 0; state && e < state->entry_count; e++ )
        {
            uint32_t id = state->entries[e].id;

            if( id >= cls->base && id <= cls->limit && (int64_t)id > floor )
                floor = id;
        }
        next = (uint64_t)(floor + 1);
        for( int i = 0; i < count; i++ )
            members += !items[i].pinned && items[i].id_class == c;
        for( int i = 0; ok && i < count; i++ )
        {
            struct pr_item* item = &items[i];

            if( item->pinned || assigned[i] || item->id_class != c )
                continue;
            while( next <= cls->limit && pr_idset_has(&taken, (uint32_t)next) )
                next++;
            if( next > cls->limit )
            {
                ok = pr_fail(ctx->err, item->file, item->line,
                             "%s is full in class %s: %d names need ids in %u..%u, and '%s' "
                             "has none left",
                             what, cls->label, members, cls->base, cls->limit, item->name);
                break;
            }
            item->id = (uint32_t)next++;
            pr_idset_add(&taken, item->id);
        }
    }
    pr_idset_free(&taken);
    pr_map_free(&names);
    RSCACHE_FREE(pins);
    RSCACHE_FREE(assigned);
    return ok;
}

/* The namespace's classes from the policy, copied as labels too. */
static int
pr_classes(
    struct pr_ctx* ctx,
    const struct RSCache_PackRevIndex* index,
    const struct RSCache_PackRevType* type,
    struct RSCache_PackRevIdClass* classes,
    char*** out_labels,
    int* out_count)
{
    const struct RSCache_PackRevPolicy* policy = ctx->options->policy;
    int count;

    if( !policy )
    {
        classes[0].label = "all";
        classes[0].after_pinned = 1;
        classes[0].base = 0;
        classes[0].limit = 0xFFFFFFFFu;
        count = 1;
    }
    else
        count = policy->classes(policy->ctx, ctx->config, index, type, classes,
                                RSCACHE_PACKREV_MAX_CLASSES);
    assert(count >= 1);
    assert(count <= RSCACHE_PACKREV_MAX_CLASSES);
    *out_labels = RSCACHE_MALLOC((size_t)count * sizeof(**out_labels));
    assert(*out_labels);
    for( int c = 0; c < count; c++ )
    {
        assert(classes[c].label);
        assert(pr_label_ok(classes[c].label, strlen(classes[c].label)));
        assert(classes[c].base <= classes[c].limit);
        for( int d = 0; d < c; d++ )
            assert(strcmp(classes[c].label, classes[d].label) != 0);
        (*out_labels)[c] = pr_strdup(classes[c].label);
    }
    *out_count = count;
    return count;
}

static int
pr_classify(
    struct pr_ctx* ctx,
    const struct RSCache_PackRevIndex* index,
    const struct RSCache_PackRevType* type,
    const struct RSCache_PackRevGroup* group,
    const struct RSCache_PackRevRecord* record,
    int class_count)
{
    const struct RSCache_PackRevPolicy* policy = ctx->options->policy;
    int c;

    if( !policy )
        return 0;
    c = policy->classify(policy->ctx, ctx->config, index, type, group, record);
    assert(c >= 0);
    assert(c < class_count);
    return c;
}

static int
pr_assign_groups(
    struct pr_ctx* ctx,
    int index_slot)
{
    struct RSCache_PackRevIndex* index = &ctx->config->indexes[index_slot];
    struct RSCache_PackRevIdClass classes[RSCACHE_PACKREV_MAX_CLASSES];
    struct pr_item* items = RSCACHE_MALLOC(((size_t)index->group_count + 1) * sizeof(*items));
    char what[32];
    int class_count;
    int ok;

    assert(items);
    class_count = pr_classes(ctx, index, NULL, classes, &index->class_labels, &index->class_count);
    for( int g = 0; g < index->group_count; g++ )
    {
        struct RSCache_PackRevGroup* group = &index->groups[g];

        if( !group->pinned )
            group->id_class = pr_classify(ctx, index, NULL, group, NULL, class_count);
        items[g].name = group->name;
        items[g].id = group->id;
        items[g].pinned = group->pinned;
        items[g].id_class = group->id_class;
        items[g].file = group->pack;
        items[g].line = group->line;
    }
    snprintf(what, sizeof(what), "index %u", index->id);
    ok = pr_assign(ctx, what, items, index->group_count, classes, class_count,
                   pr_state_find(ctx, 1, NULL, index->id), &index->retired,
                   &index->retired_count);
    for( int g = 0; g < index->group_count; g++ )
    {
        index->groups[g].id = items[g].id;
        if( index->groups[g].type )
            index->groups[g].type->group = items[g].id;
    }
    RSCACHE_FREE(items);
    return ok;
}

static int
pr_assign_records(
    struct pr_ctx* ctx,
    int type_slot)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    struct RSCache_PackRevType* type = config->types[type_slot];
    const struct RSCache_PackRevIndex* index = &config->indexes[pr_index_slot(ctx, type->index, 0)];
    const struct RSCache_PackRevGroup* group =
        &index->groups[pr_map_get(&ctx->group_maps[pr_index_slot(ctx, type->index, 0)], type->name)];
    struct RSCache_PackRevIdClass classes[RSCACHE_PACKREV_MAX_CLASSES];
    struct pr_item* items = RSCACHE_MALLOC(((size_t)type->record_count + 1) * sizeof(*items));
    char what[600];
    int class_count;
    int ok;

    assert(items);
    class_count = pr_classes(ctx, index, type, classes, &type->class_labels, &type->class_count);
    for( int r = 0; r < type->record_count; r++ )
    {
        struct RSCache_PackRevRecord* record = &type->records[r];

        if( !record->pinned )
            record->id_class = pr_classify(ctx, index, type, group, record, class_count);
        items[r].name = record->name;
        items[r].id = record->id;
        items[r].pinned = record->pinned;
        items[r].id_class = record->id_class;
        items[r].file = type->tables[record->table].path;
        items[r].line = record->line;
    }
    snprintf(what, sizeof(what), "type %s", type->name);
    ok = pr_assign(ctx, what, items, type->record_count, classes, class_count,
                   pr_state_find(ctx, 0, type->name, 0), &type->retired, &type->retired_count);
    for( int r = 0; r < type->record_count; r++ )
        type->records[r].id = items[r].id;
    RSCACHE_FREE(items);
    return ok;
}

/* ---- finishing ---------------------------------------------------------- */

static void
pr_sort_slots(
    int count,
    const char* (*name_of)(const void*, int),
    uint32_t (*id_of)(const void*, int),
    const void* base,
    int** out_by_name,
    int** out_by_id)
{
    struct pr_name_slot* names = RSCACHE_MALLOC(((size_t)count + 1) * sizeof(*names));
    struct pr_id_slot* ids = RSCACHE_MALLOC(((size_t)count + 1) * sizeof(*ids));
    int* by_name = RSCACHE_MALLOC(((size_t)count + 1) * sizeof(*by_name));
    int* by_id = RSCACHE_MALLOC(((size_t)count + 1) * sizeof(*by_id));

    assert(names);
    assert(ids);
    assert(by_name);
    assert(by_id);
    for( int i = 0; i < count; i++ )
    {
        names[i].name = name_of(base, i);
        names[i].slot = i;
        ids[i].id = id_of(base, i);
        ids[i].slot = i;
    }
    qsort(names, (size_t)count, sizeof(*names), pr_name_slot_cmp);
    qsort(ids, (size_t)count, sizeof(*ids), pr_id_slot_cmp);
    for( int i = 0; i < count; i++ )
    {
        by_name[i] = names[i].slot;
        by_id[i] = ids[i].slot;
    }
    RSCACHE_FREE(names);
    RSCACHE_FREE(ids);
    *out_by_name = by_name;
    *out_by_id = by_id;
}

static const char*
pr_record_name(
    const void* base,
    int i)
{
    return ((const struct RSCache_PackRevRecord*)base)[i].name;
}

static uint32_t
pr_record_id(
    const void* base,
    int i)
{
    return ((const struct RSCache_PackRevRecord*)base)[i].id;
}

static const char*
pr_group_name(
    const void* base,
    int i)
{
    return ((const struct RSCache_PackRevGroup*)base)[i].name;
}

static uint32_t
pr_group_id(
    const void* base,
    int i)
{
    return ((const struct RSCache_PackRevGroup*)base)[i].id;
}

static int
pr_index_cmp(
    const void* a,
    const void* b)
{
    uint32_t x = ((const struct RSCache_PackRevIndex*)a)->id;
    uint32_t y = ((const struct RSCache_PackRevIndex*)b)->id;

    return x < y ? -1 : x > y ? 1 : 0;
}

/* State sections for namespaces the content no longer has: kept so their ids
 * stay spent if the namespace comes back. */
static void
pr_keep_orphans(struct pr_ctx* ctx)
{
    struct RSCache_PackRevConfig* config = ctx->config;
    struct pr_buf buf = { NULL, 0, 0 };

    for( int s = 0; s < ctx->state_count; s++ )
    {
        const struct pr_state_section* section = &ctx->state[s];
        int found = 0;

        if( section->is_index )
            found = pr_index_slot(ctx, section->index, 0) >= 0;
        else
            found = pr_map_get(&ctx->type_map, section->type) >= 0;
        if( found )
            continue;
        if( section->is_index )
            pr_buf_printf(&buf, "[index %u]\n", section->index);
        else
            pr_buf_printf(&buf, "[type %s]\n", section->type);
        for( int e = 0; e < section->entry_count; e++ )
            pr_buf_printf(&buf, "%s=%u %s\n", section->entries[e].name, section->entries[e].id,
                          section->entries[e].label);
    }
    config->orphan_state = buf.data;
}

enum RSCache_PackRevResult
RSCache_PackRevLoad(
    const char* path,
    const struct RSCache_PackRevLoadOptions* options,
    struct RSCache_PackRevConfig* out,
    struct RSCache_PackRevError* err)
{
    struct pr_ctx ctx;
    char* top;
    int ok;

    assert(path);
    assert(options);
    assert(out);
    assert(err);
    if( options->policy )
    {
        assert(options->policy->classes);
        assert(options->policy->classify);
    }
    memset(out, 0, sizeof(*out));
    memset(err, 0, sizeof(*err));
    memset(&ctx, 0, sizeof(ctx));
    ctx.config = out;
    ctx.options = options;
    ctx.err = err;
    out->path = pr_strdup(path);
    out->revision = -1;
    out->hash = 0xcbf29ce484222325ull;

    top = pr_resolve(".", path);
    ok = pr_load_revconfig(&ctx, top, NULL, 0);
    RSCACHE_FREE(top);

    if( ok && out->output_count == 0 )
        ok = pr_fail(err, path, 0, "no [dat2_pack:<output>] section");
    for( int o = 0; ok && o < out->output_count; o++ )
    {
        if( !(ctx.have_master & (1u << o)) )
            ok = pr_fail(err, out->outputs[o].revconfig, out->outputs[o].line,
                         "[dat2_pack:%s] states no master_index", out->outputs[o].name);
        for( int i = 0; ok && i < out->index_count; i++ )
        {
            const struct RSCache_PackRevIndex* index = &out->indexes[i];

            if( !(index->outputs & (1u << o)) || index->id != out->outputs[o].master_index )
                continue;
            for( int p = 0; p < index->pack_count; p++ )
            {
                if( index->packs[p].output == o )
                {
                    ok = pr_fail(err, index->packs[p].revconfig, index->packs[p].line,
                                 "index %u is %s's master index", index->id,
                                 out->outputs[o].name);
                    break;
                }
            }
        }
    }
    if( ok )
        ok = pr_read_packs(&ctx);
    for( int o = 0; ok && o < out->output_count; o++ )
    {
        if( RSCache_PackRevOutputIsClient(out->outputs[o].name) )
            ctx.client_outputs |= 1u << o;
    }
    for( int t = 0; ok && t < out->type_count; t++ )
        ok = pr_read_tables(&ctx, t);
    if( ok && options->state )
        ok = pr_parse_state(&ctx);
    for( int i = 0; ok && i < out->index_count; i++ )
        ok = pr_assign_groups(&ctx, i);
    for( int t = 0; ok && t < out->type_count; t++ )
        ok = pr_assign_records(&ctx, t);
    if( ok )
    {
        pr_keep_orphans(&ctx);
        for( int t = 0; t < out->type_count; t++ )
        {
            struct RSCache_PackRevType* type = out->types[t];

            pr_sort_slots(type->record_count, pr_record_name, pr_record_id, type->records,
                          &type->by_name, &type->by_id);
        }
        for( int i = 0; i < out->index_count; i++ )
        {
            struct RSCache_PackRevIndex* index = &out->indexes[i];

            pr_sort_slots(index->group_count, pr_group_name, pr_group_id, index->groups,
                          &index->by_name, &index->by_id);
        }
    }
    pr_ctx_free(&ctx);
    if( out->index_count > 1 )
        qsort(out->indexes, (size_t)out->index_count, sizeof(*out->indexes), pr_index_cmp);
    if( !ok )
        return RSCACHE_PACKREV_ERROR;
    if( ctx.restarts > 0 )
    {
        *err = ctx.restart;
        if( ctx.restarts > 1 )
        {
            size_t used = strlen(err->message);

            snprintf(err->message + used, sizeof(err->message) - used, " (and %d more)",
                     ctx.restarts - 1);
        }
        return RSCACHE_PACKREV_RESTART;
    }
    return RSCACHE_PACKREV_OK;
}

/* ---- lookups ------------------------------------------------------------ */

int
RSCache_PackRevOutputIsClient(const char* name)
{
    assert(name);
    return strcmp(name, "client") == 0;
}

int
RSCache_PackRevOutputNamed(
    const struct RSCache_PackRevConfig* config,
    const char* name)
{
    assert(config);
    assert(name);
    for( int o = 0; o < config->output_count; o++ )
    {
        if( strcmp(config->outputs[o].name, name) == 0 )
            return o;
    }
    return -1;
}

int
RSCache_PackRevValueNext(
    const struct RSCache_PackRevConfig* config,
    const char* section,
    const char* key,
    int after)
{
    assert(config);
    assert(section);
    assert(after >= -1);
    for( int i = after + 1; i < config->value_count; i++ )
    {
        const struct RSCache_PackRevValue* value = &config->values[i];

        if( strcmp(value->section, section) == 0 && (!key || strcmp(value->key, key) == 0) )
            return i;
    }
    return -1;
}

struct RSCache_PackRevIndex*
RSCache_PackRevIndexFind(
    const struct RSCache_PackRevConfig* config,
    uint32_t id)
{
    int lo = 0;
    int hi;

    assert(config);
    hi = config->index_count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;

        if( config->indexes[mid].id == id )
            return &config->indexes[mid];
        if( config->indexes[mid].id < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

struct RSCache_PackRevGroup*
RSCache_PackRevGroupFind(
    const struct RSCache_PackRevIndex* index,
    uint32_t id)
{
    int lo = 0;
    int hi;

    assert(index);
    assert(index->by_id || index->group_count == 0);
    hi = index->group_count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;
        struct RSCache_PackRevGroup* group = &index->groups[index->by_id[mid]];

        if( group->id == id )
            return group;
        if( group->id < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

struct RSCache_PackRevGroup*
RSCache_PackRevGroupNamed(
    const struct RSCache_PackRevIndex* index,
    const char* name)
{
    int lo = 0;
    int hi;

    assert(index);
    assert(name);
    assert(index->by_name || index->group_count == 0);
    hi = index->group_count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;
        struct RSCache_PackRevGroup* group = &index->groups[index->by_name[mid]];
        int c = strcmp(group->name, name);

        if( c == 0 )
            return group;
        if( c < 0 )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

struct RSCache_PackRevType*
RSCache_PackRevTypeNamed(
    const struct RSCache_PackRevConfig* config,
    const char* name)
{
    assert(config);
    assert(name);
    for( int t = 0; t < config->type_count; t++ )
    {
        if( strcmp(config->types[t]->name, name) == 0 )
            return config->types[t];
    }
    return NULL;
}

const struct RSCache_PackRevRecord*
RSCache_PackRevRecordNamed(
    const struct RSCache_PackRevType* type,
    const char* name)
{
    int lo = 0;
    int hi;

    assert(type);
    assert(name);
    assert(type->by_name || type->record_count == 0);
    hi = type->record_count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;
        const struct RSCache_PackRevRecord* record = &type->records[type->by_name[mid]];
        int c = strcmp(record->name, name);

        if( c == 0 )
            return record;
        if( c < 0 )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

const struct RSCache_PackRevRecord*
RSCache_PackRevRecordFind(
    const struct RSCache_PackRevType* type,
    uint32_t id)
{
    int lo = 0;
    int hi;

    assert(type);
    assert(type->by_id || type->record_count == 0);
    hi = type->record_count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;
        const struct RSCache_PackRevRecord* record = &type->records[type->by_id[mid]];

        if( record->id == id )
            return record;
        if( record->id < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* ---- writing the build state -------------------------------------------- */

struct pr_state_row
{
    const char* name;
    uint32_t id;
    const char* label;
};

static int
pr_state_row_cmp(
    const void* a,
    const void* b)
{
    uint32_t x = ((const struct pr_state_row*)a)->id;
    uint32_t y = ((const struct pr_state_row*)b)->id;

    return x < y ? -1 : x > y ? 1 : 0;
}

static void
pr_state_section_write(
    struct pr_buf* buf,
    const char* header,
    struct pr_state_row* rows,
    int count)
{
    if( count == 0 )
        return;
    qsort(rows, (size_t)count, sizeof(*rows), pr_state_row_cmp);
    pr_buf_printf(buf, "%s\n", header);
    for( int i = 0; i < count; i++ )
        pr_buf_printf(buf, "%s=%u %s\n", rows[i].name, rows[i].id, rows[i].label);
}

char*
RSCache_PackRevStateWrite(
    const struct RSCache_PackRevConfig* config,
    size_t* out_length)
{
    struct pr_buf buf = { NULL, 0, 0 };

    assert(config);
    assert(out_length);
    pr_buf_printf(&buf,
                  "; pack build state (rscache_packrevconfig.h): the id and class each unpinned\n"
                  "; name was given, retired names included. Beside the build outputs, never\n"
                  "; committed; removing it renumbers on the next build.\n");
    for( int t = 0; t < config->type_count; t++ )
    {
        const struct RSCache_PackRevType* type = config->types[t];
        int total = type->record_count + type->retired_count;
        struct pr_state_row* rows = RSCACHE_MALLOC(((size_t)total + 1) * sizeof(*rows));
        char header[600];
        int count = 0;

        assert(rows);
        for( int r = 0; r < type->record_count; r++ )
        {
            if( type->records[r].pinned )
                continue;
            rows[count].name = type->records[r].name;
            rows[count].id = type->records[r].id;
            rows[count].label = type->class_labels[type->records[r].id_class];
            count++;
        }
        for( int r = 0; r < type->retired_count; r++ )
        {
            rows[count].name = type->retired[r].name;
            rows[count].id = type->retired[r].id;
            rows[count].label = type->retired[r].id_class;
            count++;
        }
        snprintf(header, sizeof(header), "[type %s]", type->name);
        pr_state_section_write(&buf, header, rows, count);
        RSCACHE_FREE(rows);
    }
    for( int i = 0; i < config->index_count; i++ )
    {
        const struct RSCache_PackRevIndex* index = &config->indexes[i];
        int total = index->group_count + index->retired_count;
        struct pr_state_row* rows = RSCACHE_MALLOC(((size_t)total + 1) * sizeof(*rows));
        char header[32];
        int count = 0;

        assert(rows);
        for( int g = 0; g < index->group_count; g++ )
        {
            if( index->groups[g].pinned )
                continue;
            rows[count].name = index->groups[g].name;
            rows[count].id = index->groups[g].id;
            rows[count].label = index->class_labels[index->groups[g].id_class];
            count++;
        }
        for( int r = 0; r < index->retired_count; r++ )
        {
            rows[count].name = index->retired[r].name;
            rows[count].id = index->retired[r].id;
            rows[count].label = index->retired[r].id_class;
            count++;
        }
        snprintf(header, sizeof(header), "[index %u]", index->id);
        pr_state_section_write(&buf, header, rows, count);
        RSCACHE_FREE(rows);
    }
    if( config->orphan_state )
        pr_buf_printf(&buf, "%s", config->orphan_state);
    *out_length = buf.length;
    return buf.data;
}

void
RSCache_PackRevStateFree(char* state)
{
    RSCACHE_FREE(state);
}

/* ---- the stamp ---------------------------------------------------------- */

void
RSCache_PackStampInit(
    struct RSCache_PackStamp* stamp,
    const char* name,
    uint64_t layout_hash,
    uint32_t master_crc,
    const void* tag,
    uint32_t tag_length)
{
    assert(stamp);
    assert(name);
    assert(name[0]);
    assert(strlen(name) < RSCACHE_PACKSTAMP_NAME_MAX);
    assert(tag_length <= RSCACHE_PACKSTAMP_TAG_MAX);
    if( tag_length > 0 )
        assert(tag);
    memset(stamp, 0, sizeof(*stamp));
    snprintf(stamp->name, sizeof(stamp->name), "%s", name);
    stamp->layout_hash = layout_hash;
    stamp->master_crc = master_crc;
    stamp->tag_length = tag_length;
    if( tag_length > 0 )
        memcpy(stamp->tag, tag, tag_length);
}

int
RSCache_PackStampWrite(
    const struct RSCache_PackStamp* stamp,
    char* out,
    size_t out_size)
{
    char hex[RSCACHE_PACKSTAMP_TAG_MAX * 2 + 1];

    assert(stamp);
    assert(out);
    assert(stamp->tag_length <= RSCACHE_PACKSTAMP_TAG_MAX);
    for( uint32_t i = 0; i < stamp->tag_length; i++ )
        snprintf(hex + 2 * i, 3, "%02x", stamp->tag[i]);
    hex[2 * stamp->tag_length] = '\0';
    assert(stamp->name[0]);
    return snprintf(out, out_size,
                    "; the build these caches belong to (rscache_packrevconfig.h)\n"
                    "name = %s\n"
                    "layout_hash = %016" PRIx64 "\n"
                    "master_crc = %08" PRIx32 "\n"
                    "tag =%s%s\n",
                    stamp->name, stamp->layout_hash, stamp->master_crc,
                    stamp->tag_length ? " " : "", hex);
}

static int
pr_hex_digit(int c)
{
    if( isdigit(c) )
        return c - '0';
    if( c >= 'a' && c <= 'f' )
        return c - 'a' + 10;
    if( c >= 'A' && c <= 'F' )
        return c - 'A' + 10;
    return -1;
}

static int
pr_hex(
    const char* text,
    size_t length,
    size_t want,
    uint64_t* out)
{
    uint64_t value = 0;

    if( length != want )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        int digit = pr_hex_digit((unsigned char)text[i]);

        if( digit < 0 )
            return 0;
        value = value * 16 + (uint64_t)digit;
    }
    *out = value;
    return 1;
}

int
RSCache_PackStampParse(
    const char* text,
    size_t length,
    struct RSCache_PackStamp* out)
{
    size_t at = 0;
    int line_no = 0;
    const char* line;
    size_t line_length;
    int have_name = 0;
    int have_hash = 0;
    int have_crc = 0;
    int have_tag = 0;

    assert(text);
    assert(out);
    memset(out, 0, sizeof(*out));
    while( pr_next_line(text, length, &at, &line, &line_length, &line_no) )
    {
        const char* key;
        const char* value;
        size_t key_length;
        size_t value_length;
        uint64_t number;

        if( line_length == 0 )
            continue;
        if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) )
            return 0;
        if( pr_key_is(key, key_length, "name") )
        {
            if( have_name || value_length == 0 || value_length >= RSCACHE_PACKSTAMP_NAME_MAX )
                return RSCACHE_PACKSTAMP_BAD;
            memcpy(out->name, value, value_length);
            out->name[value_length] = '\0';
            have_name = 1;
        }
        else if( pr_key_is(key, key_length, "layout_hash") )
        {
            if( have_hash || !pr_hex(value, value_length, 16, &number) )
                return 0;
            out->layout_hash = number;
            have_hash = 1;
        }
        else if( pr_key_is(key, key_length, "master_crc") )
        {
            if( have_crc || !pr_hex(value, value_length, 8, &number) )
                return 0;
            out->master_crc = (uint32_t)number;
            have_crc = 1;
        }
        else if( pr_key_is(key, key_length, "tag") )
        {
            if( have_tag || value_length % 2 != 0 ||
                value_length / 2 > RSCACHE_PACKSTAMP_TAG_MAX )
                return 0;
            for( size_t i = 0; i < value_length / 2; i++ )
            {
                int hi = pr_hex_digit((unsigned char)value[2 * i]);
                int lo = pr_hex_digit((unsigned char)value[2 * i + 1]);

                if( hi < 0 || lo < 0 )
                    return 0;
                out->tag[i] = (uint8_t)(hi * 16 + lo);
            }
            out->tag_length = (uint32_t)(value_length / 2);
            have_tag = 1;
        }
        else
            return 0;
    }
    if( !(have_hash && have_crc && have_tag) )
        return RSCACHE_PACKSTAMP_BAD;
    /* Every other field read: a stamp from before the name was written. */
    if( !have_name )
        return RSCACHE_PACKSTAMP_OLD;
    return RSCACHE_PACKSTAMP_OK;
}

int
RSCache_PackStampNameOf(
    const char* path,
    char* out,
    size_t out_size)
{
    const char* base;
    size_t length;

    assert(path);
    assert(out);
    assert(out_size > 0);
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    length = strlen(base);
    if( length > 4 && strcmp(base + length - 4, ".ini") == 0 )
        length -= 4;
    if( length == 0 || length >= out_size || length >= RSCACHE_PACKSTAMP_NAME_MAX )
        return 0;
    memcpy(out, base, length);
    out[length] = '\0';
    return 1;
}

int
RSCache_PackStampMatch(
    const struct RSCache_PackStamp* a,
    const struct RSCache_PackStamp* b)
{
    assert(a);
    assert(b);
    return strcmp(a->name, b->name) == 0 && a->layout_hash == b->layout_hash &&
           a->master_crc == b->master_crc &&
           a->tag_length == b->tag_length && memcmp(a->tag, b->tag, a->tag_length) == 0;
}

/* ---- the master index --------------------------------------------------- */

/* The container part of a 255/i record: its framed length, without the u16
 * or u32 version trailer a local cache appends. 0 for anything else. */
static int
pr_reference_container(
    const uint8_t* data,
    size_t size,
    size_t* out_container)
{
    size_t container;
    size_t trailer;

    if( size == 0 || data[0] > 2 )
        return 0;
    if( !RSCache_ArchiveRawContainerLength(data, size, &container) )
        return 0;
    trailer = size - container;
    if( trailer != 0 && trailer != 2 && trailer != 4 )
        return 0;
    *out_container = container;
    return 1;
}

int
RSCache_MasterIndexEntryFromContainer(
    const uint8_t* data,
    size_t size,
    struct RSCache_MasterIndexEntry* out)
{
    struct RSCache_Dat2DiskArchive archive;
    size_t container;
    int format;

    assert(data);
    assert(out);
    memset(out, 0, sizeof(*out));
    if( !pr_reference_container(data, size, &container) || container > 0x7FFFFFFF )
        return 0;
    memset(&archive, 0, sizeof(archive));
    archive.data = RSCACHE_MALLOC(container);
    assert(archive.data);
    memcpy(archive.data, data, container);
    archive.data_size = (int)container;
    archive.file_count = -1;
    if( !RSCache_ArchiveDecryptDecompress(&archive, NULL) || archive.data_size < 1 )
    {
        RSCACHE_FREE(archive.data);
        return 0;
    }
    /* The reference table's own header: format, then (6 and up) version. */
    format = (uint8_t)archive.data[0];
    if( format < 5 || format > 7 || (format >= 6 && archive.data_size < 5) )
    {
        RSCACHE_FREE(archive.data);
        return 0;
    }
    if( format >= 6 )
    {
        const uint8_t* v = (const uint8_t*)archive.data + 1;

        out->version = ((uint32_t)v[0] << 24) | ((uint32_t)v[1] << 16) | ((uint32_t)v[2] << 8) |
                       (uint32_t)v[3];
    }
    RSCACHE_FREE(archive.data);
    out->present = 1;
    out->crc = RSCache_Crc32Buffer(data, container);
    return 1;
}

uint8_t*
RSCache_MasterIndexEncode(
    const struct RSCache_MasterIndexEntry* entries,
    int count,
    size_t* out_size)
{
    size_t body;
    uint8_t* master;
    uint8_t* at;

    assert(entries);
    assert(out_size);
    assert(count >= 0);
    assert(count <= RSCACHE_MASTER_INDEX_MAX_ENTRIES);
    body = (size_t)count * 8u;
    master = RSCACHE_MALLOC(5u + body);
    assert(master);
    at = master;
    *at++ = 0;
    *at++ = (uint8_t)(body >> 24);
    *at++ = (uint8_t)(body >> 16);
    *at++ = (uint8_t)(body >> 8);
    *at++ = (uint8_t)body;
    for( int i = 0; i < count; i++ )
    {
        uint32_t crc = entries[i].present ? entries[i].crc : 0;
        uint32_t version = entries[i].present ? entries[i].version : 0;

        *at++ = (uint8_t)(crc >> 24);
        *at++ = (uint8_t)(crc >> 16);
        *at++ = (uint8_t)(crc >> 8);
        *at++ = (uint8_t)crc;
        *at++ = (uint8_t)(version >> 24);
        *at++ = (uint8_t)(version >> 16);
        *at++ = (uint8_t)(version >> 8);
        *at++ = (uint8_t)version;
    }
    *out_size = 5u + body;
    return master;
}

uint8_t*
RSCache_MasterIndexBuild(
    struct RSCache_Dat2Disk* disk,
    size_t* out_size,
    uint32_t* out_crc,
    char* err,
    size_t err_size)
{
    struct RSCache_MasterIndexEntry entries[RSCACHE_MASTER_INDEX_MAX_ENTRIES];
    int highest = -1;
    uint8_t* master;

    assert(disk);
    assert(out_size);
    assert(out_crc);
    assert(err);
    memset(entries, 0, sizeof(entries));
    for( int i = 0; i < RSCACHE_DAT2_DISK_TABLE_CAPACITY; i++ )
    {
        struct RSCache_ReferenceTable* table = RSCache_Dat2DiskReferenceTable(disk, i);
        struct RSCache_Dat2DiskArchive* raw;
        size_t container;

        if( !table )
            continue;
        raw = RSCache_Dat2DiskArchiveNewLoadRaw(disk, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, i);
        if( !raw )
        {
            snprintf(err, err_size, "%s: reference table %d is decoded but 255/%d cannot be read",
                     disk->directory, i, i);
            return NULL;
        }
        if( !pr_reference_container((const uint8_t*)raw->data, (size_t)raw->data_size,
                                    &container) )
        {
            snprintf(err, err_size, "%s: 255/%d is not a reference-table container",
                     disk->directory, i);
            RSCache_Dat2DiskArchiveFree(raw);
            return NULL;
        }
        entries[i].present = 1;
        entries[i].crc = RSCache_Crc32Buffer((const uint8_t*)raw->data, container);
        entries[i].version = (uint32_t)table->version;
        highest = i;
        RSCache_Dat2DiskArchiveFree(raw);
    }
    if( highest < 0 )
    {
        snprintf(err, err_size, "%s: the cache has no reference table", disk->directory);
        return NULL;
    }
    master = RSCache_MasterIndexEncode(entries, highest + 1, out_size);
    *out_crc = RSCache_Crc32Buffer(master, *out_size);
    return master;
}

void
RSCache_MasterIndexFree(uint8_t* master)
{
    RSCACHE_FREE(master);
}
