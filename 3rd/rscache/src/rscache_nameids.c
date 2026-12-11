#include "rscache_nameids.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

uint32_t
RSCache_ServerOnlyIdBase(int64_t high_water)
{
    if( RSCACHE_SERVER_ONLY_BAND != 0u )
        return RSCACHE_SERVER_ONLY_BAND;
    return (uint32_t)(high_water + 1);
}

static char*
nameids_strdup(const char* s)
{
    size_t n = strlen(s) + 1;
    char* d = malloc(n);

    assert(d);
    memcpy(d, s, n);
    return d;
}

static int
nameids_cmp_str(
    const void* a,
    const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

static int
nameids_is_dir(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

/* Every directory under `<root>/ported`, sorted by name. */
static void
nameids_lanes(
    const char* root,
    struct RSCache_NameIds* out)
{
    char path[2048];
    DIR* dir;
    struct dirent* entry;
    int capacity = 0;

    snprintf(path, sizeof(path), "%s/ported", root);
    dir = opendir(path);
    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        char sub[2600];

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(sub, sizeof(sub), "%s/%s", path, entry->d_name);
        if( !nameids_is_dir(sub) )
            continue;
        if( out->lane_count == capacity )
        {
            capacity = capacity ? capacity * 2 : 8;
            out->lanes = realloc(out->lanes, sizeof(*out->lanes) * (size_t)capacity);
            assert(out->lanes);
        }
        out->lanes[out->lane_count++] = nameids_strdup(entry->d_name);
    }
    closedir(dir);
    qsort(out->lanes, (size_t)out->lane_count, sizeof(*out->lanes), nameids_cmp_str);
}

/* A table line, comments and whitespace stripped: 0 blank or comment, 1
 * pinned (`*out_id` set), 2 unpinned. -1 when it is neither. `name` holds the
 * name. */
static int
nameids_parse_line(
    char* line,
    int64_t* out_id,
    char** out_name)
{
    char* s = line;
    char* end;
    char* eq;

    while( *s == ' ' || *s == '\t' )
        s++;
    end = s + strlen(s);
    while( end > s && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t') )
        *--end = '\0';
    if( !*s || (s[0] == '/' && s[1] == '/') || s[0] == '#' || s[0] == ';' )
        return 0;
    for( char* c = s; *c; c++ )
    {
        if( (c[0] == ' ' || c[0] == '\t') )
        {
            *c = '\0';
            break;
        }
    }
    eq = strchr(s, '=');
    if( !eq )
    {
        if( !*s )
            return -1;
        *out_name = s;
        return 2;
    }
    *eq = '\0';
    if( s == eq || !eq[1] )
        return -1;
    for( char* d = s; *d; d++ )
    {
        if( *d < '0' || *d > '9' )
            return -1;
    }
    *out_id = strtoll(s, NULL, 10);
    *out_name = eq + 1;
    return 1;
}

/* The highest `id=` of an `id=name` file, or -1. A missing file is none. */
static int64_t
nameids_file_high(const char* path)
{
    FILE* f = fopen(path, "rb");
    char line[4096];
    int64_t high = -1;

    if( !f )
        return -1;
    while( fgets(line, sizeof(line), f) )
    {
        int64_t id = -1;
        char* name = NULL;

        if( nameids_parse_line(line, &id, &name) == 1 && id > high )
            high = id;
    }
    fclose(f);
    return high;
}

struct nameids_line
{
    char* name;
    int64_t id; /* -1: unpinned */
    int lane;
    int line;
};

/* Every line of one table, appended to `lines`. 0 on a malformed line. */
static int
nameids_read_table(
    const char* path,
    int lane,
    struct nameids_line** lines,
    int* count,
    int* capacity,
    char* err,
    int err_size)
{
    FILE* f = fopen(path, "rb");
    char buf[4096];
    int number = 0;

    if( !f )
        return 1;
    while( fgets(buf, sizeof(buf), f) )
    {
        int64_t id = -1;
        char* name = NULL;
        int kind;

        number++;
        kind = nameids_parse_line(buf, &id, &name);
        if( kind == 0 )
            continue;
        if( kind < 0 )
        {
            if( err )
                snprintf(err, (size_t)err_size, "%s:%d: a name table line is `id=name` or `name`", path,
                         number);
            fclose(f);
            return 0;
        }
        if( *count == *capacity )
        {
            *capacity = *capacity ? *capacity * 2 : 256;
            *lines = realloc(*lines, sizeof(**lines) * (size_t)*capacity);
            assert(*lines);
        }
        (*lines)[*count].name = nameids_strdup(name);
        (*lines)[*count].id = kind == 1 ? id : -1;
        (*lines)[*count].lane = lane;
        (*lines)[*count].line = number;
        (*count)++;
    }
    fclose(f);
    return 1;
}

/* Open addressing over the rows' names, for the duplicate rule. */
static uint32_t
nameids_hash(const char* s)
{
    uint32_t h = 2166136261u;

    for( ; *s; s++ )
    {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

int
RSCache_NameIdsLoad(
    const char* content_root,
    const char* ns,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    char path[2600];
    struct nameids_line* lines = NULL;
    int line_count = 0;
    int line_capacity = 0;
    int* slots = NULL;
    uint32_t mask;
    uint32_t next;
    int ok = 1;

    assert(content_root);
    assert(ns);
    assert(out);

    memset(out, 0, sizeof(*out));
    snprintf(out->ns, sizeof(out->ns), "%s", ns);
    nameids_lanes(content_root, out);

    /* The high-water mark: the cache's member index and every lane's. */
    snprintf(path, sizeof(path), "%s/configs/all.%s.compack", content_root, ns);
    out->high_water = nameids_file_high(path);
    for( int l = 0; l < out->lane_count; l++ )
    {
        int64_t high;

        snprintf(path, sizeof(path), "%s/ported/%s/configs/all.%s.compack", content_root, out->lanes[l], ns);
        high = nameids_file_high(path);
        if( high > out->high_water )
            out->high_water = high;
    }

    snprintf(path, sizeof(path), "%s/pack/%s.names", content_root, ns);
    ok = nameids_read_table(path, -1, &lines, &line_count, &line_capacity, err, err_size);
    for( int l = 0; ok && l < out->lane_count; l++ )
    {
        snprintf(path, sizeof(path), "%s/ported/%s/pack/%s.names", content_root, out->lanes[l], ns);
        ok = nameids_read_table(path, l, &lines, &line_count, &line_capacity, err, err_size);
    }
    for( int i = 0; ok && i < line_count; i++ )
    {
        if( lines[i].id > out->high_water )
            out->high_water = lines[i].id;
    }
    out->server_base = RSCache_ServerOnlyIdBase(out->high_water);

    /* Each line's distinct name (`line_name[i]`), by first appearance, and
     * the name's pin: a name pinned in any table has that id in every table.
     * A lane may pin a name the root lists unpinned (the lane's client holds
     * it, the root's does not); two pins must agree. */
    {
        int distinct = 0;
        int* line_name = malloc(sizeof(*line_name) * (size_t)(line_count ? line_count : 1));
        int* first = malloc(sizeof(*first) * (size_t)(line_count ? line_count : 1));
        int64_t* pin = malloc(sizeof(*pin) * (size_t)(line_count ? line_count : 1));
        uint32_t* ids = malloc(sizeof(*ids) * (size_t)(line_count ? line_count : 1));
        uint8_t* seen = calloc((size_t)(line_count ? line_count : 1), 1);

        assert(line_name);
        assert(first);
        assert(pin);
        assert(ids);
        assert(seen);
        mask = 1;
        while( mask < (uint32_t)line_count * 2u + 2u )
            mask <<= 1;
        slots = malloc(sizeof(*slots) * mask);
        assert(slots);
        for( uint32_t k = 0; k < mask; k++ )
            slots[k] = -1;
        mask -= 1;
        for( int i = 0; ok && i < line_count; i++ )
        {
            uint32_t at = nameids_hash(lines[i].name) & mask;
            int d = -1;

            while( slots[at] >= 0 )
            {
                if( strcmp(lines[first[slots[at]]].name, lines[i].name) == 0 )
                {
                    d = slots[at];
                    break;
                }
                at = (at + 1) & mask;
            }
            if( d < 0 )
            {
                d = distinct++;
                first[d] = i;
                pin[d] = -1;
                slots[at] = d;
            }
            line_name[i] = d;
            if( lines[i].id >= 0 )
            {
                if( pin[d] >= 0 && pin[d] != lines[i].id )
                {
                    if( err )
                        snprintf(err, (size_t)err_size, "%s: `%s` is pinned at %lld and at %lld (line %d)", ns,
                                 lines[i].name, (long long)pin[d], (long long)lines[i].id, lines[i].line);
                    ok = 0;
                }
                pin[d] = lines[i].id;
            }
        }
        /* The ids: a pin, else the next server-only id in order of first
         * appearance (table order, then line order). */
        next = out->server_base;
        for( int d = 0; d < distinct; d++ )
            ids[d] = pin[d] >= 0 ? (uint32_t)pin[d] : next++;
        /* One row per line: its own table's pinned-ness, the name's id; a
         * name's later lines are repeats. */
        if( ok && line_count > 0 )
        {
            out->rows = malloc(sizeof(*out->rows) * (size_t)line_count);
            assert(out->rows);
            for( int i = 0; i < line_count; i++ )
            {
                struct RSCache_NameId* row = &out->rows[out->count++];
                int d = line_name[i];

                row->name = lines[i].name;
                lines[i].name = NULL;
                row->id = ids[d];
                row->pinned = lines[i].id >= 0;
                row->lane = lines[i].lane;
                row->line = lines[i].line;
                row->repeat = seen[d];
                seen[d] = 1;
            }
        }
        free(line_name);
        free(first);
        free(pin);
        free(ids);
        free(seen);
    }
    for( int i = 0; i < line_count; i++ )
        free(lines[i].name);
    free(lines);
    free(slots);
    if( !ok )
        RSCache_NameIdsFree(out);
    return ok;
}

int
RSCache_NameTableLoad(
    const char* path,
    const char* ns,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    struct nameids_line* lines = NULL;
    int line_count = 0;
    int line_capacity = 0;
    int ok = 1;
    FILE* probe;

    assert(path);
    assert(ns);
    assert(out);
    memset(out, 0, sizeof(*out));
    snprintf(out->ns, sizeof(out->ns), "%s", ns);
    out->high_water = -1;

    /* A world names its tables (a revconfig's group lines): a missing one is
     * a broken layout, not an empty namespace. */
    probe = fopen(path, "rb");
    if( !probe )
    {
        if( err )
            snprintf(err, (size_t)err_size, "%s: the name table does not exist", path);
        return 0;
    }
    fclose(probe);

    if( !nameids_read_table(path, -1, &lines, &line_count, &line_capacity, err, err_size) )
        ok = 0;
    for( int i = 0; ok && i < line_count; i++ )
    {
        if( lines[i].id < 0 )
        {
            if( err )
                snprintf(err, (size_t)err_size,
                         "%s:%d: `%s` is not pinned: a world's own table states the ids its "
                         "client holds (`id=name`), and a server-only name of ours is the "
                         "tree's (pack/%s.names)",
                         path, lines[i].line, lines[i].name, ns);
            ok = 0;
            break;
        }
        for( int j = 0; j < i; j++ )
        {
            if( strcmp(lines[j].name, lines[i].name) == 0 || lines[j].id == lines[i].id )
            {
                if( err )
                    snprintf(err, (size_t)err_size,
                             "%s:%d: `%lld=%s` binds a name or id line %d already bound", path,
                             lines[i].line, (long long)lines[i].id, lines[i].name, lines[j].line);
                ok = 0;
                break;
            }
        }
    }
    if( ok && line_count > 0 )
    {
        out->rows = calloc((size_t)line_count, sizeof(*out->rows));
        assert(out->rows);
        for( int i = 0; i < line_count; i++ )
        {
            out->rows[i].name = lines[i].name;
            lines[i].name = NULL;
            out->rows[i].id = (uint32_t)lines[i].id;
            out->rows[i].pinned = 1;
            out->rows[i].lane = -1;
            out->rows[i].line = lines[i].line;
            if( lines[i].id > out->high_water )
                out->high_water = lines[i].id;
        }
        out->count = line_count;
    }
    out->server_base = RSCache_ServerOnlyIdBase(out->high_water);
    for( int i = 0; i < line_count; i++ )
        free(lines[i].name);
    free(lines);
    if( !ok )
        RSCache_NameIdsFree(out);
    return ok;
}

void
RSCache_NameIdsFree(struct RSCache_NameIds* ids)
{
    if( !ids )
        return;
    for( int i = 0; i < ids->count; i++ )
        free(ids->rows[i].name);
    free(ids->rows);
    for( int l = 0; l < ids->lane_count; l++ )
        free(ids->lanes[l]);
    free(ids->lanes);
    memset(ids, 0, sizeof(*ids));
}

const struct RSCache_NameId*
RSCache_NameIdsFind(
    const struct RSCache_NameIds* ids,
    const char* name)
{
    assert(ids);
    assert(name);
    for( int i = 0; i < ids->count; i++ )
    {
        if( strcmp(ids->rows[i].name, name) == 0 )
            return &ids->rows[i];
    }
    return NULL;
}
