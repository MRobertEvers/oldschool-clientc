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

int
RSCache_TreeRev(
    const char* content_root,
    char* rev,
    size_t rev_size)
{
    char path[2048];
    char line[1024];
    FILE* meta;
    int in_cache = 0;

    assert(content_root);
    assert(rev);
    assert(rev_size > 0);
    rev[0] = '\0';
    snprintf(path, sizeof(path), "%s/meta.ini", content_root);
    meta = fopen(path, "rb");
    if( !meta )
        return 0;
    while( !rev[0] && fgets(line, sizeof(line), meta) )
    {
        char* s = line;
        char* end;
        char* eq;

        while( *s == ' ' || *s == '\t' )
            s++;
        /* `;` and `#` start a comment, as configparser reads the file. */
        end = s + strcspn(s, ";#\r\n");
        while( end > s && (end[-1] == ' ' || end[-1] == '\t') )
            end--;
        *end = '\0';
        if( s[0] == '[' )
        {
            in_cache = strcmp(s, "[cache]") == 0;
            continue;
        }
        eq = strchr(s, '=');
        if( !in_cache || !eq )
            continue;
        {
            char* key_end = eq;
            char* value = eq + 1;

            while( key_end > s && (key_end[-1] == ' ' || key_end[-1] == '\t') )
                key_end--;
            while( *value == ' ' || *value == '\t' )
                value++;
            if( (size_t)(key_end - s) == strlen("rev_name") && strncmp(s, "rev_name", 8) == 0 &&
                value[0] )
                snprintf(rev, rev_size, "%s", value);
        }
    }
    fclose(meta);
    return rev[0] != '\0';
}

int
RSCache_TreePackDir(
    const char* content_root,
    char* out,
    size_t out_size)
{
    char rev[256];

    assert(content_root);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( !RSCache_TreeRev(content_root, rev, sizeof(rev)) )
        return 0;
    snprintf(out, out_size, "%s/pack/%s", content_root, rev);
    return 1;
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

/* Open documents that stand for files (RSCache_NameIdsLoadOverlay). */
struct nameids_overlay
{
    const char* root;
    const struct RSCache_NameIdsText* texts;
    int count;
};

/* The text standing for `path` (`<root>/<relative>`), or NULL to read the file. */
static const struct RSCache_NameIdsText*
nameids_overlay_find(
    const struct nameids_overlay* overlay,
    const char* path)
{
    size_t root_length;

    if( !overlay )
        return NULL;
    root_length = strlen(overlay->root);
    if( strncmp(path, overlay->root, root_length) != 0 || path[root_length] != '/' )
        return NULL;
    for( int i = 0; i < overlay->count; i++ )
    {
        if( strcmp(path + root_length + 1, overlay->texts[i].path) == 0 )
            return &overlay->texts[i];
    }
    return NULL;
}

/* A line reader over a file, or over the overlay's text standing for it. */
struct nameids_reader
{
    FILE* f;
    const char* text;
    size_t length;
    size_t at;
};

/* 0 when there is neither (a missing file). */
static int
nameids_open(
    struct nameids_reader* reader,
    const struct nameids_overlay* overlay,
    const char* path)
{
    const struct RSCache_NameIdsText* text = nameids_overlay_find(overlay, path);

    memset(reader, 0, sizeof(*reader));
    if( text )
    {
        /* An open document with no text is an empty file, not a missing one. */
        reader->text = text->text ? text->text : "";
        reader->length = text->text ? text->length : 0;
        return 1;
    }
    reader->f = fopen(path, "rb");
    return reader->f != NULL;
}

/* The next line into `line` (as fgets: its newline kept, cut at `size`). */
static int
nameids_next(
    struct nameids_reader* reader,
    char* line,
    size_t size)
{
    size_t n = 0;

    if( reader->f )
        return fgets(line, (int)size, reader->f) != NULL;
    if( reader->at >= reader->length )
        return 0;
    while( reader->at < reader->length && n + 1 < size )
    {
        char const c = reader->text[reader->at++];

        line[n++] = c;
        if( c == '\n' )
            break;
    }
    line[n] = '\0';
    return 1;
}

static void
nameids_close(struct nameids_reader* reader)
{
    if( reader->f )
        fclose(reader->f);
    memset(reader, 0, sizeof(*reader));
}

/* The highest `id=` of an `id=name` file, or -1. A missing file is none. */
static int64_t
nameids_file_high(
    const struct nameids_overlay* overlay,
    const char* path)
{
    struct nameids_reader reader;
    char line[4096];
    int64_t high = -1;

    if( !nameids_open(&reader, overlay, path) )
        return -1;
    while( nameids_next(&reader, line, sizeof(line)) )
    {
        int64_t id = -1;
        char* name = NULL;

        if( nameids_parse_line(line, &id, &name) == 1 && id > high )
            high = id;
    }
    nameids_close(&reader);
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
    const struct nameids_overlay* overlay,
    const char* path,
    int lane,
    struct nameids_line** lines,
    int* count,
    int* capacity,
    char* err,
    int err_size)
{
    struct nameids_reader reader;
    char buf[4096];
    int number = 0;

    if( !nameids_open(&reader, overlay, path) )
        return 1;
    while( nameids_next(&reader, buf, sizeof(buf)) )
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
            nameids_close(&reader);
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
    nameids_close(&reader);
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

/* A type whose every record ships in the client that packs it: a world
 * must state the id it ships (`id=name`), never leave it to the band. */
static int
nameids_client_type(const char* ns)
{
    return strcmp(ns, "loc") == 0 || strcmp(ns, "npc") == 0 || strcmp(ns, "obj") == 0;
}

/* A world table's own rules, on its lines `[from, to)`: each name and id
 * once, and no unpinned line of a client type. */
static int
nameids_check_world(
    const char* path,
    const char* ns,
    const struct nameids_line* lines,
    int from,
    int to,
    char* err,
    int err_size)
{
    for( int i = from; i < to; i++ )
    {
        if( lines[i].id < 0 && nameids_client_type(ns) )
        {
            if( err )
                snprintf(err, (size_t)err_size,
                         "%s:%d: `%s` is not pinned: every %s record ships in the world's "
                         "client, so its table states the id (`id=name`)",
                         path, lines[i].line, lines[i].name, ns);
            return 0;
        }
        for( int j = from; j < i; j++ )
        {
            if( strcmp(lines[j].name, lines[i].name) == 0 ||
                (lines[i].id >= 0 && lines[j].id == lines[i].id) )
            {
                if( err )
                    snprintf(err, (size_t)err_size,
                             "%s:%d: `%s` binds a name or id line %d already bound", path,
                             lines[i].line, lines[i].name, lines[j].line);
                return 0;
            }
        }
    }
    return 1;
}

static int
nameids_load(
    const struct nameids_overlay* overlay,
    const char* content_root,
    const char* ns,
    const char* world_table,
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
    out->high_water = nameids_file_high(overlay, path);
    for( int l = 0; l < out->lane_count; l++ )
    {
        int64_t high;

        snprintf(path, sizeof(path), "%s/ported/%s/configs/all.%s.compack", content_root, out->lanes[l], ns);
        high = nameids_file_high(overlay, path);
        if( high > out->high_water )
            out->high_water = high;
    }

    /* Every world's pins too (configs/<world>/<ns>.names, a folder a
     * `.revision` file marks): ids a world's client ships, which a record
     * the tree pins must never take. */
    {
        DIR* worlds;
        struct dirent* entry;

        snprintf(path, sizeof(path), "%s/configs", content_root);
        worlds = opendir(path);
        while( worlds && (entry = readdir(worlds)) != NULL )
        {
            struct stat st;
            int64_t high;

            if( entry->d_name[0] == '.' )
                continue;
            snprintf(path, sizeof(path), "%s/configs/%s/.revision", content_root, entry->d_name);
            if( stat(path, &st) != 0 )
                continue;
            snprintf(path, sizeof(path), "%s/configs/%s/%s.names", content_root, entry->d_name, ns);
            high = nameids_file_high(overlay, path);
            if( high > out->high_water )
                out->high_water = high;
        }
        if( worlds )
            closedir(worlds);
    }

    /* The tree's own table, in its revision's folder (RSCache_TreePackDir); a
     * tree that names no revision has none. */
    {
        char tree_pack[2048];

        if( RSCache_TreePackDir(content_root, tree_pack, sizeof(tree_pack)) )
        {
            snprintf(path, sizeof(path), "%s/%s.names", tree_pack, ns);
            ok = nameids_read_table(overlay, path, -1, &lines, &line_count, &line_capacity, err,
                                    err_size);
        }
    }
    for( int l = 0; ok && l < out->lane_count; l++ )
    {
        snprintf(path, sizeof(path), "%s/ported/%s/pack/%s.names", content_root, out->lanes[l], ns);
        ok = nameids_read_table(overlay, path, l, &lines, &line_count, &line_capacity, err, err_size);
    }
    /* A world's own table last: its unpinned names number after the tree's,
     * so the tree's ids are the same with or without it. A world names its
     * tables, so a missing one is a broken layout. */
    if( ok && world_table )
    {
        struct nameids_reader probe;
        int from = line_count;

        if( !nameids_open(&probe, overlay, world_table) )
        {
            if( err )
                snprintf(err, (size_t)err_size, "%s: the name table does not exist", world_table);
            ok = 0;
        }
        else
        {
            nameids_close(&probe);
            ok = nameids_read_table(overlay, world_table, RSCACHE_NAMEIDS_WORLD, &lines, &line_count,
                                    &line_capacity, err, err_size) &&
                 nameids_check_world(world_table, ns, lines, from, line_count, err, err_size);
        }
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
RSCache_NameIdsLoad(
    const char* content_root,
    const char* ns,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    return nameids_load(NULL, content_root, ns, NULL, out, err, err_size);
}

int
RSCache_NameIdsLoadOverlay(
    const char* content_root,
    const char* ns,
    const char* world_table,
    const struct RSCache_NameIdsText* texts,
    int text_count,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    struct nameids_overlay overlay;

    assert(content_root);
    assert(text_count >= 0);
    assert(texts || text_count == 0);
    for( int i = 0; i < text_count; i++ )
    {
        assert(texts[i].path);
        assert(texts[i].path[0] != '/');
    }
    overlay.root = content_root;
    overlay.texts = texts;
    overlay.count = text_count;
    /* null-sentinel: no world table is the tree alone */
    return nameids_load(&overlay, content_root, ns, world_table, out, err, err_size);
}

int
RSCache_NameIdsLoadWorld(
    const char* content_root,
    const char* ns,
    const char* world_table,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    assert(world_table);
    return nameids_load(NULL, content_root, ns, world_table, out, err, err_size);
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
