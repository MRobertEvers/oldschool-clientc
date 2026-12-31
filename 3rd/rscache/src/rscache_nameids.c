#include "rscache_nameids.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t
RSCache_ServerOnlyIdBase(const char* ns)
{
    assert(ns);
    return strcmp(ns, "inv") == 0 ? RSCACHE_SERVER_ONLY_INV_BAND : RSCACHE_SERVER_ONLY_BAND;
}

int
RSCache_NameIdLineIsClient(
    const char* ns,
    int stated,
    uint32_t id,
    char* why,
    size_t why_size)
{
    assert(ns);
    assert(why);
    if( strcmp(ns, "inv") != 0 )
        return stated ? 1 : 0;
    if( !stated )
    {
        snprintf(why, why_size,
                 "an inventory of ours states its id (`<id>=<name>`, %u to %u): the client is sent "
                 "it, so it may not move when another name goes",
                 RSCACHE_SERVER_ONLY_INV_BAND, RSCACHE_SERVER_ONLY_INV_MAX);
        return -1;
    }
    if( id > RSCACHE_SERVER_ONLY_INV_MAX )
    {
        snprintf(why, why_size,
                 "inventory id %u is past %u, the last one the wire carries (rscache_nameids.h)", id,
                 RSCACHE_SERVER_ONLY_INV_MAX);
        return -1;
    }
    return id < RSCACHE_SERVER_ONLY_INV_BAND;
}

uint64_t
RSCache_NameIdMix(
    const char* name,
    uint32_t id)
{
    uint64_t h = 14695981039346656037ull ^ id;

    assert(name);
    for( const char* s = name; *s; s++ )
        h = (h ^ (unsigned char)*s) * 1099511628211ull;
    /* Summed over a table: the last step spreads a one-letter difference. */
    h ^= h >> 32;
    return h * 0x9e3779b97f4a7c15ull;
}

int
RSCache_NameIdsManifestRow(
    const char* path,
    const char* rel,
    char* out,
    size_t out_size)
{
    struct RSCache_NameIds ids;
    const char* ns;
    char name[64];
    char err[1600];
    size_t length;
    uint64_t sum = 0;
    uint32_t last = 0;
    int ours = 0;
    int written;

    assert(path);
    assert(rel);
    assert(out);
    if( strncmp(rel, "pack/", 5) != 0 || !(ns = strchr(rel + 5, '/')) )
        return 0;
    ns++;
    length = strlen(ns);
    /* `<index>_<name>.pack` places groups; every other `<ns>.pack` is a table. */
    if( strchr(ns, '/') || length <= 5 || length - 5 >= sizeof(name) ||
        strcmp(ns + length - 5, ".pack") != 0 || (ns[0] >= '0' && ns[0] <= '9') )
        return 0;
    snprintf(name, sizeof(name), "%.*s", (int)(length - 5), ns);
    if( !RSCache_NameIdsLoadTable(path, name, &ids, err, (int)sizeof(err)) )
        return 0;
    for( int i = 0; i < ids.count; i++ )
    {
        if( ids.rows[i].pinned )
            continue;
        ours++;
        sum += RSCache_NameIdMix(ids.rows[i].name, ids.rows[i].id);
        if( ids.rows[i].id > last )
            last = ids.rows[i].id;
    }
    RSCache_NameIdsFree(&ids);
    if( !ours )
        return 0;
    written = snprintf(out, out_size, "ids %s %u %016llx %s\n", name, last, (unsigned long long)sum, rel);
    assert(written > 0 && (size_t)written < out_size);
    return written;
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

int
RSCache_TreeWorlds(
    const char* content_root,
    char (*out)[RSCACHE_WORLD_NAME_MAX],
    int max)
{
    char path[2048];
    char line[4096];
    FILE* meta;
    int in_worlds = 0;
    int count = 0;

    assert(content_root);
    assert(out);
    assert(max > 0);
    snprintf(path, sizeof(path), "%s/meta.ini", content_root);
    meta = fopen(path, "rb");
    if( !meta )
        return 0;
    while( fgets(line, sizeof(line), meta) )
    {
        char* s = line;
        char* end;
        char* eq;
        char* value;

        while( *s == ' ' || *s == '\t' )
            s++;
        end = s + strcspn(s, ";#\r\n");
        *end = '\0';
        if( s[0] == '[' )
        {
            in_worlds = strncmp(s, "[worlds]", 8) == 0;
            continue;
        }
        eq = strchr(s, '=');
        if( !in_worlds || !eq )
            continue;
        value = eq + 1;
        *eq = '\0';
        while( eq > s && (eq[-1] == ' ' || eq[-1] == '\t') )
            *--eq = '\0';
        if( strcmp(s, "list") != 0 )
            continue;
        for( char* word = strtok(value, " \t"); word && count < max; word = strtok(NULL, " \t") )
        {
            assert(strlen(word) < RSCACHE_WORLD_NAME_MAX);
            snprintf(out[count++], RSCACHE_WORLD_NAME_MAX, "%s", word);
        }
    }
    fclose(meta);
    return count;
}

int
RSCache_NameIdsTablePath(
    const char* content_root,
    const char* world,
    const char* ns,
    char* out,
    size_t out_size)
{
    char rev[256];

    assert(content_root);
    assert(ns);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    /* null-sentinel: no world is the tree's own revision */
    if( !world )
    {
        if( !RSCache_TreeRev(content_root, rev, sizeof(rev)) )
            return 0;
        world = rev;
    }
    snprintf(out, out_size, "%s/pack/%s/%s.pack", content_root, world, ns);
    return 1;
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

struct nameids_line
{
    char* name;
    int64_t id; /* -1: unpinned */
    int line;
};

/* Every line of one table, appended to `lines`. 0 on a malformed line. */
static int
nameids_read_table(
    const struct nameids_overlay* overlay,
    const char* path,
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
        (*lines)[*count].line = number;
        (*count)++;
    }
    nameids_close(&reader);
    return 1;
}

/* Open addressing over the rows' names and ids, for the stated-twice rule. */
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
RSCache_NameIdsMustPin(const char* ns)
{
    assert(ns);
    return strcmp(ns, "loc") == 0 || strcmp(ns, "npc") == 0 || strcmp(ns, "obj") == 0;
}

/* Each name once and each pinned id once; no bare client-type line. A table
 * that restates another world's names states each with the partner that
 * world gives it, so a name or id twice is a restatement gone wrong. */
static int
nameids_check(
    const char* path,
    const char* ns,
    const struct nameids_line* lines,
    int count,
    char* err,
    int err_size)
{
    uint32_t mask = 1;
    int* by_name;
    int* by_id;
    int ok = 1;

    while( mask < (uint32_t)count * 2u + 2u )
        mask <<= 1;
    by_name = malloc(sizeof(*by_name) * mask);
    by_id = malloc(sizeof(*by_id) * mask);
    assert(by_name);
    assert(by_id);
    for( uint32_t k = 0; k < mask; k++ )
    {
        by_name[k] = -1;
        by_id[k] = -1;
    }
    mask -= 1;
    for( int i = 0; ok && i < count; i++ )
    {
        uint32_t at = nameids_hash(lines[i].name) & mask;

        if( lines[i].id < 0 && RSCache_NameIdsMustPin(ns) )
        {
            if( err )
                snprintf(err, (size_t)err_size,
                         "%s:%d: `%s` is not pinned: every %s record ships in the world's "
                         "client, so its table states the id (`id=name`)",
                         path, lines[i].line, lines[i].name, ns);
            ok = 0;
            break;
        }
        while( by_name[at] >= 0 )
        {
            const struct nameids_line* other = &lines[by_name[at]];

            if( strcmp(other->name, lines[i].name) == 0 )
            {
                if( err )
                    snprintf(err, (size_t)err_size,
                             "%s:%d: `%s` is stated twice (line %d too): a table names each "
                             "record once",
                             path, lines[i].line, lines[i].name, other->line);
                ok = 0;
                break;
            }
            at = (at + 1) & mask;
        }
        if( !ok )
            break;
        by_name[at] = i;
        if( lines[i].id < 0 )
            continue;
        at = (uint32_t)((uint64_t)lines[i].id * 2654435761u) & mask;
        while( by_id[at] >= 0 )
        {
            const struct nameids_line* other = &lines[by_id[at]];

            if( other->id == lines[i].id )
            {
                if( err )
                    snprintf(err, (size_t)err_size,
                             "%s:%d: id %lld is `%s` here and `%s` on line %d: an id is one "
                             "record's",
                             path, lines[i].line, (long long)lines[i].id, lines[i].name,
                             other->name, other->line);
                ok = 0;
                break;
            }
            at = (at + 1) & mask;
        }
        by_id[at] = i;
    }
    free(by_name);
    free(by_id);
    return ok;
}

static int
nameids_load(
    const struct nameids_overlay* overlay,
    const char* path,
    const char* ns,
    int required,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    struct nameids_line* lines = NULL;
    int line_count = 0;
    int line_capacity = 0;
    uint32_t next;
    int ok = 1;

    assert(path);
    assert(ns);
    assert(out);

    memset(out, 0, sizeof(*out));
    snprintf(out->ns, sizeof(out->ns), "%s", ns);
    out->high_water = -1;
    {
        struct nameids_reader probe;

        if( !nameids_open(&probe, overlay, path) )
        {
            if( required )
            {
                if( err )
                    snprintf(err, (size_t)err_size, "%s: the id table does not exist", path);
                return 0;
            }
            out->server_base = RSCache_ServerOnlyIdBase(ns);
            out->server_next = out->server_base;
            return 1;
        }
        nameids_close(&probe);
    }
    ok = nameids_read_table(overlay, path, &lines, &line_count, &line_capacity, err, err_size) &&
         nameids_check(path, ns, lines, line_count, err, err_size);
    out->server_base = RSCache_ServerOnlyIdBase(ns);
    /* One row per line: a pin, else the next server-only id in line order. */
    next = out->server_base;
    out->server_next = next;
    if( ok && line_count > 0 )
    {
        out->rows = malloc(sizeof(*out->rows) * (size_t)line_count);
        assert(out->rows);
        for( int i = 0; i < line_count; i++ )
        {
            struct RSCache_NameId* row = &out->rows[out->count++];

            row->name = lines[i].name;
            lines[i].name = NULL;
            row->line = lines[i].line;
            row->id = lines[i].id >= 0 ? (uint32_t)lines[i].id : next;
            {
                char why[256];
                int client =
                    RSCache_NameIdLineIsClient(ns, lines[i].id >= 0, row->id, why, sizeof(why));

                if( client < 0 )
                {
                    if( ok && err )
                        snprintf(err, (size_t)err_size, "%s:%d: `%s`: %s", path, row->line, row->name,
                                 why);
                    ok = 0;
                    continue;
                }
                row->pinned = (uint8_t)client;
            }
            if( row->pinned && (int64_t)row->id > out->high_water )
                out->high_water = row->id;
            if( !row->pinned && row->id >= next )
                next = row->id + 1;
        }
        out->server_next = next;
    }
    for( int i = 0; i < line_count; i++ )
        free(lines[i].name);
    free(lines);
    if( !ok )
    {
        RSCache_NameIdsFree(out);
        return ok;
    }
    /* The name index RSCache_NameIdsFind reads. */
    {
        uint32_t size = 1;

        while( size < (uint32_t)out->count * 2u + 2u )
            size <<= 1;
        out->slots = malloc(sizeof(*out->slots) * size);
        assert(out->slots);
        for( uint32_t k = 0; k < size; k++ )
            out->slots[k] = -1;
        out->slot_mask = size - 1;
        for( int r = 0; r < out->count; r++ )
        {
            uint32_t at = nameids_hash(out->rows[r].name) & out->slot_mask;

            while( out->slots[at] >= 0 )
                at = (at + 1) & out->slot_mask;
            out->slots[at] = r;
        }
    }
    return ok;
}

int
RSCache_NameIdsLoadTable(
    const char* path,
    const char* ns,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    return nameids_load(NULL, path, ns, 1, out, err, err_size);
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

    assert(content_root);
    assert(ns);
    assert(out);
    if( !RSCache_NameIdsTablePath(content_root, NULL, ns, path, sizeof(path)) )
    {
        memset(out, 0, sizeof(*out));
        snprintf(out->ns, sizeof(out->ns), "%s", ns);
        out->high_water = -1;
        out->server_base = RSCache_ServerOnlyIdBase(ns);
        out->server_next = out->server_base;
        return 1;
    }
    return nameids_load(NULL, path, ns, 0, out, err, err_size);
}

int
RSCache_NameIdsLoadOverlay(
    const char* content_root,
    const char* ns,
    const char* table,
    const struct RSCache_NameIdsText* texts,
    int text_count,
    struct RSCache_NameIds* out,
    char* err,
    int err_size)
{
    struct nameids_overlay overlay;
    char path[2600];

    assert(content_root);
    assert(ns);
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
    /* null-sentinel: no table is the tree revision's table of `ns` */
    if( table )
        snprintf(path, sizeof(path), "%s/%s", content_root, table);
    else if( !RSCache_NameIdsTablePath(content_root, NULL, ns, path, sizeof(path)) )
    {
        memset(out, 0, sizeof(*out));
        snprintf(out->ns, sizeof(out->ns), "%s", ns);
        out->high_water = -1;
        out->server_base = RSCache_ServerOnlyIdBase(ns);
        out->server_next = out->server_base;
        return 1;
    }
    return nameids_load(&overlay, path, ns, 0, out, err, err_size);
}

void
RSCache_NameIdsFree(struct RSCache_NameIds* ids)
{
    if( !ids )
        return;
    for( int i = 0; i < ids->count; i++ )
        free(ids->rows[i].name);
    free(ids->rows);
    free(ids->slots);
    memset(ids, 0, sizeof(*ids));
}

const struct RSCache_NameId*
RSCache_NameIdsFind(
    const struct RSCache_NameIds* ids,
    const char* name)
{
    assert(ids);
    assert(name);
    /* null-sentinel: a namespace with no table loaded no index and no rows */
    if( !ids->slots )
        return NULL;
    for( uint32_t at = nameids_hash(name) & ids->slot_mask; ids->slots[at] >= 0;
         at = (at + 1) & ids->slot_mask )
    {
        if( strcmp(ids->rows[ids->slots[at]].name, name) == 0 )
            return &ids->rows[ids->slots[at]];
    }
    return NULL;
}


int
RSCache_WorldRev(
    const char* content_root,
    const char* world,
    char* out,
    size_t out_size)
{
    char path[2048];
    char line[4096];
    FILE* ini;
    int in_sources = 0;

    assert(content_root);
    assert(world);
    assert(out);
    assert(out_size > 0);
    snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content_root, world, world);
    ini = fopen(path, "rb");
    if( !ini )
        return 0;
    snprintf(out, out_size, "%s", world);
    while( fgets(line, sizeof(line), ini) )
    {
        char* s = line;
        char* end;
        char* eq;
        char* value;

        while( *s == ' ' || *s == '\t' )
            s++;
        end = s + strcspn(s, ";#\r\n");
        while( end > s && (end[-1] == ' ' || end[-1] == '\t') )
            end--;
        *end = '\0';
        if( s[0] == '[' )
        {
            in_sources = strcmp(s, "[sources]") == 0;
            continue;
        }
        eq = strchr(s, '=');
        if( !in_sources || !eq )
            continue;
        value = eq + 1;
        *eq = '\0';
        while( eq > s && (eq[-1] == ' ' || eq[-1] == '\t') )
            *--eq = '\0';
        while( *value == ' ' || *value == '\t' )
            value++;
        if( strcmp(s, "rev") == 0 && value[0] )
            snprintf(out, out_size, "%s", value);
    }
    fclose(ini);
    return 1;
}

int
RSCache_WorldStatement(
    const char* content_root,
    const char* world,
    const char* name,
    char* out,
    size_t out_size)
{
    char path[2048];
    char line[4096];
    FILE* ini;
    int in_statements = 0;
    int found = 0;

    assert(content_root);
    assert(world);
    assert(name);
    assert(out);
    assert(out_size > 0);
    snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content_root, world, world);
    ini = fopen(path, "rb");
    if( !ini )
        return 0;
    while( !found && fgets(line, sizeof(line), ini) )
    {
        char* s = line;
        char* end;
        char* eq;
        char* value;

        while( *s == ' ' || *s == '\t' )
            s++;
        end = s + strcspn(s, ";#\r\n");
        while( end > s && (end[-1] == ' ' || end[-1] == '\t') )
            end--;
        *end = '\0';
        if( s[0] == '[' )
        {
            in_statements = strcmp(s, "[statements]") == 0;
            continue;
        }
        eq = strchr(s, '=');
        if( !in_statements || !eq )
            continue;
        value = eq + 1;
        *eq = '\0';
        while( eq > s && (eq[-1] == ' ' || eq[-1] == '\t') )
            *--eq = '\0';
        while( *value == ' ' || *value == '\t' )
            value++;
        if( strcmp(s, name) != 0 || !value[0] )
            continue;
        snprintf(out, out_size, "%s/pack/%s/%s", content_root, world, value);
        found = 1;
    }
    fclose(ini);
    return found;
}

int
RSCache_MemberIdsLoad(
    const char* path,
    uint8_t** out_bits,
    uint32_t* out_count)
{
    char line[1024];
    FILE* file;
    uint8_t* bits = NULL;
    uint32_t count = 0;

    assert(path);
    assert(out_bits);
    assert(out_count);
    *out_bits = NULL;
    *out_count = 0;
    file = fopen(path, "rb");
    if( !file )
        return 0;
    while( fgets(line, sizeof(line), file) )
    {
        char* end;
        unsigned long id;

        if( line[0] < '0' || line[0] > '9' )
            continue; /* a comment or a blank line */
        id = strtoul(line, &end, 10);
        if( *end != '=' || id >= RSCACHE_SERVER_ONLY_BAND )
            continue;
        if( id >= count )
        {
            uint32_t grown_count = count ? count : 1024;
            uint8_t* grown;

            while( grown_count <= id )
                grown_count *= 2;
            grown = realloc(bits, grown_count / 8);
            assert(grown);
            memset(grown + count / 8, 0, (grown_count - count) / 8);
            bits = grown;
            count = grown_count;
        }
        bits[id / 8] |= (uint8_t)(1u << (id % 8));
    }
    fclose(file);
    *out_bits = bits;
    *out_count = count;
    return 1;
}

static const struct RSCache_NameIds* g_restated_sort;

static int
restated_by_id(
    const void* a,
    const void* b)
{
    uint32_t const x = g_restated_sort->rows[*(const int*)a].id;
    uint32_t const y = g_restated_sort->rows[*(const int*)b].id;

    return x < y ? -1 : x > y ? 1 : 0;
}

/** The row of `ids` pinned at `id`, by `order` (its pinned rows sorted by
 *  id), or NULL. */
static const struct RSCache_NameId*
restated_pinned_at(
    const struct RSCache_NameIds* ids,
    const int* order,
    int count,
    uint32_t id)
{
    int lo = 0;
    int hi = count - 1;

    while( lo <= hi )
    {
        int const mid = (lo + hi) / 2;
        uint32_t const at = ids->rows[order[mid]].id;

        if( at == id )
            return &ids->rows[order[mid]];
        if( at < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

int
RSCache_NameIdsCheckRestated(
    const char* content_root,
    const char* world,
    const char* ns,
    const struct RSCache_NameIds* own,
    const char* own_path,
    char* err,
    int err_size)
{
    char worlds[64][RSCACHE_WORLD_NAME_MAX];
    char rev[RSCACHE_WORLD_NAME_MAX];
    int count;

    assert(content_root);
    assert(world);
    assert(ns);
    assert(own);
    assert(own_path);
    assert(err);
    assert(err_size > 0);
    err[0] = '\0';
    if( !RSCache_WorldRev(content_root, world, rev, sizeof(rev)) )
        return 1;
    count = RSCache_TreeWorlds(content_root, worlds, 64);
    for( int w = 0; w < count; w++ )
    {
        char other_rev[RSCACHE_WORLD_NAME_MAX];
        char path[2048];
        struct RSCache_NameIds other;
        int* order;
        int pinned = 0;
        int ok = 1;
        FILE* probe;

        if( strcmp(worlds[w], world) == 0 )
            continue;
        if( !RSCache_WorldRev(content_root, worlds[w], other_rev, sizeof(other_rev))
            || strcmp(other_rev, rev) != 0 )
            continue;
        snprintf(path, sizeof(path), "%s/pack/%s/%s.pack", content_root, worlds[w], ns);
        probe = fopen(path, "rb");
        if( !probe )
            continue;
        fclose(probe);
        if( !RSCache_NameIdsLoadTable(path, ns, &other, err, err_size) )
            return 0;
        order = malloc(sizeof(*order) * (size_t)(other.count > 0 ? other.count : 1));
        assert(order);
        for( int r = 0; r < other.count; r++ )
            if( other.rows[r].pinned )
                order[pinned++] = r;
        g_restated_sort = &other;
        qsort(order, (size_t)pinned, sizeof(*order), restated_by_id);
        g_restated_sort = NULL;
        for( int r = 0; ok && r < own->count; r++ )
        {
            const struct RSCache_NameId* mine = &own->rows[r];
            const struct RSCache_NameId* theirs = RSCache_NameIdsFind(&other, mine->name);

            if( theirs && theirs->id != mine->id )
            {
                snprintf(err, (size_t)err_size,
                         "%s:%d: `%s` is %u here and %u in %s:%d: worlds on %s restate one another, "
                         "so a name has one id in every table",
                         own_path, mine->line, mine->name, mine->id, theirs->id, path, theirs->line, rev);
                ok = 0;
                break;
            }
            if( mine->pinned )
            {
                theirs = restated_pinned_at(&other, order, pinned, mine->id);
                if( theirs && strcmp(theirs->name, mine->name) != 0 )
                {
                    snprintf(err, (size_t)err_size,
                             "%s:%d: id %u is `%s` here and `%s` in %s:%d: worlds on %s restate one "
                             "another, so an id has one name in every table",
                             own_path, mine->line, mine->id, mine->name, theirs->name, path, theirs->line,
                             rev);
                    ok = 0;
                }
            }
        }
        free(order);
        RSCache_NameIdsFree(&other);
        if( !ok )
            return 0;
    }
    return 1;
}
