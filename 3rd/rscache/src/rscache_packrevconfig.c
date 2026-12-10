#include "rscache_packrevconfig.h"
#include "rscache_alloc.h"

#include "checksum.h"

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

static int
pr_fail(
    char* err,
    size_t err_size,
    const char* format,
    ...)
{
    va_list args;

    if( err && err_size > 0 )
    {
        va_start(args, format);
        vsnprintf(err, err_size, format, args);
        va_end(args);
    }
    return 0;
}

/* One line of `text` at `*at`: [start, end) trimmed, with a `;` comment and a
 * whole-line `#` or `//` comment removed. 0 at the end of the text. */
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
    while( stop < end && text[stop] != ';' )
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
pr_ends_with(
    const char* text,
    const char* suffix)
{
    size_t a = strlen(text);
    size_t b = strlen(suffix);

    return a >= b && strcmp(text + a - b, suffix) == 0;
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

/* ---- the revconfig ------------------------------------------------------ */

static void
pr_group_free(struct RSCache_PackRevGroup* group)
{
    RSCACHE_FREE(group->name);
    for( int i = 0; i < group->table_count; i++ )
        RSCACHE_FREE(group->tables[i]);
    RSCACHE_FREE(group->tables);
    for( int i = 0; i < group->name_count; i++ )
        RSCACHE_FREE(group->names[i].name);
    RSCACHE_FREE(group->names);
    RSCACHE_FREE(group->by_id);
}

static void
pr_index_free(struct RSCache_PackRevIndex* index)
{
    RSCACHE_FREE(index->pack);
    for( int i = 0; i < index->group_count; i++ )
        pr_group_free(&index->groups[i]);
    RSCACHE_FREE(index->groups);
    index->groups = NULL;
    index->group_count = 0;
}

void
RSCache_PackRevFree(struct RSCache_PackRevConfig* config)
{
    if( !config )
        return;
    RSCACHE_FREE(config->dir);
    for( int o = 0; o < RSCACHE_PACKREV_OUTPUTS; o++ )
    {
        struct RSCache_PackRevLayout* layout = &config->outputs[o];

        for( int i = 0; i < layout->index_count; i++ )
            pr_index_free(&layout->indexes[i]);
        RSCACHE_FREE(layout->indexes);
    }
    memset(config, 0, sizeof(*config));
}

int
RSCache_PackRevParse(
    const char* text,
    size_t length,
    const char* dir,
    struct RSCache_PackRevConfig* out,
    char* err,
    size_t err_size)
{
    enum
    {
        SECTION_NONE,
        SECTION_PACK,
        SECTION_OUTPUT
    } section = SECTION_NONE;
    struct RSCache_PackRevLayout* layout = NULL;
    int have_master[RSCACHE_PACKREV_OUTPUTS] = { 0, 0 };
    int have_revision = 0;
    size_t at = 0;
    int line_no = 0;
    const char* line;
    size_t line_length;

    assert(text);
    assert(dir);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->dir = pr_strndup(dir, strlen(dir));
    out->revision = -1;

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
            if( line[line_length - 1] != ']' )
                return pr_fail(err, err_size, "line %d: unterminated section header", line_no);
            if( line_length == 6 && memcmp(line, "[pack]", 6) == 0 )
            {
                section = SECTION_PACK;
                continue;
            }
            if( line_length == 18 && memcmp(line, "[dat2_pack:client]", 18) == 0 )
                layout = &out->outputs[RSCACHE_PACKREV_CLIENT];
            else if( line_length == 18 && memcmp(line, "[dat2_pack:server]", 18) == 0 )
                layout = &out->outputs[RSCACHE_PACKREV_SERVER];
            else
                return pr_fail(err, err_size,
                               "line %d: unknown section %.*s (want [pack], [dat2_pack:client] or "
                               "[dat2_pack:server])",
                               line_no, (int)line_length, line);
            if( layout->present )
                return pr_fail(err, err_size, "line %d: %.*s twice", line_no, (int)line_length,
                               line);
            layout->present = 1;
            section = SECTION_OUTPUT;
            continue;
        }
        if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) ||
            key_length == 0 || value_length == 0 )
            return pr_fail(err, err_size, "line %d: want `key = value`, got '%.*s'", line_no,
                           (int)line_length, line);
        if( section == SECTION_NONE )
            return pr_fail(err, err_size, "line %d: a key before any section", line_no);
        if( section == SECTION_PACK )
        {
            if( key_length == 8 && memcmp(key, "revision", 8) == 0 )
            {
                if( !pr_parse_u32(value, value_length, &number) )
                    return pr_fail(err, err_size, "line %d: revision is a number", line_no);
                out->revision = (int)number;
                have_revision = 1;
            }
            else if( key_length == 5 && memcmp(key, "epoch", 5) == 0 )
            {
                if( value_length != 4 || memcmp(value, "dat2", 4) != 0 )
                    return pr_fail(err, err_size,
                                   "line %d: epoch %.*s: a pack revconfig builds dat2 caches only",
                                   line_no, (int)value_length, value);
            }
            else
                return pr_fail(err, err_size, "line %d: [pack] has no key %.*s", line_no,
                               (int)key_length, key);
            continue;
        }
        if( key_length == 12 && memcmp(key, "master_index", 12) == 0 )
        {
            if( !pr_parse_u32(value, value_length, &number) || number > 255 )
                return pr_fail(err, err_size, "line %d: master_index is 0..255", line_no);
            layout->master_index = number;
            have_master[layout - out->outputs] = 1;
            continue;
        }
        if( !pr_parse_u32(key, key_length, &number) || number > 255 )
            return pr_fail(err, err_size, "line %d: an index line is `<0..255> = <pack file>`",
                           line_no);
        for( int i = 0; i < layout->index_count; i++ )
        {
            if( layout->indexes[i].id == number )
                return pr_fail(err, err_size, "line %d: index %u twice", line_no, number);
        }
        layout->indexes = RSCACHE_REALLOC(
            layout->indexes, (size_t)(layout->index_count + 1) * sizeof(*layout->indexes));
        assert(layout->indexes);
        memset(&layout->indexes[layout->index_count], 0, sizeof(*layout->indexes));
        layout->indexes[layout->index_count].id = number;
        layout->indexes[layout->index_count].pack = pr_strndup(value, value_length);
        layout->index_count++;
    }

    if( !have_revision )
        return pr_fail(err, err_size, "[pack] states no revision");
    if( !out->outputs[0].present && !out->outputs[1].present )
        return pr_fail(err, err_size, "no [dat2_pack:client] or [dat2_pack:server] section");
    for( int o = 0; o < RSCACHE_PACKREV_OUTPUTS; o++ )
    {
        const struct RSCache_PackRevLayout* l = &out->outputs[o];
        const char* side = o == RSCACHE_PACKREV_CLIENT ? "client" : "server";

        if( !l->present )
            continue;
        if( !have_master[o] )
            return pr_fail(err, err_size, "[dat2_pack:%s] states no master_index", side);
        for( int i = 0; i < l->index_count; i++ )
        {
            if( l->indexes[i].id == l->master_index )
                return pr_fail(err, err_size, "[dat2_pack:%s]: index %u is the master index",
                               side, l->master_index);
        }
    }
    return 1;
}

int
RSCache_PackRevParsePack(
    const char* text,
    size_t length,
    int server,
    struct RSCache_PackRevIndex* index,
    char* err,
    size_t err_size)
{
    size_t at = 0;
    int line_no = 0;
    const char* line;
    size_t line_length;

    assert(text);
    assert(index);
    assert(index->group_count == 0);
    while( pr_next_line(text, length, &at, &line, &line_length, &line_no) )
    {
        const char* key;
        const char* value;
        size_t key_length;
        size_t value_length;
        const char* at_sign;
        struct RSCache_PackRevGroup* group;
        uint32_t id;

        if( line_length == 0 )
            continue;
        if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) ||
            !pr_parse_u32(key, key_length, &id) || value_length == 0 )
            return pr_fail(err, err_size, "%s line %d: want `<group> = <name>`, got '%.*s'",
                           index->pack, line_no, (int)line_length, line);
        for( int i = 0; i < index->group_count; i++ )
        {
            if( index->groups[i].id == id )
                return pr_fail(err, err_size, "%s line %d: group %u twice", index->pack, line_no,
                               id);
        }
        index->groups = RSCACHE_REALLOC(index->groups,
                                        (size_t)(index->group_count + 1) * sizeof(*index->groups));
        assert(index->groups);
        group = &index->groups[index->group_count++];
        memset(group, 0, sizeof(*group));
        group->id = id;

        at_sign = memchr(value, '@', value_length);
        if( !at_sign )
        {
            group->name = pr_strndup(value, value_length);
            continue;
        }
        {
            size_t name_length = (size_t)(at_sign - value);
            const char* cursor = at_sign + 1;
            const char* end = value + value_length;

            while( name_length > 0 && isspace((unsigned char)value[name_length - 1]) )
                name_length--;
            if( name_length == 0 )
                return pr_fail(err, err_size, "%s line %d: a `@` group names its type first",
                               index->pack, line_no);
            group->name = pr_strndup(value, name_length);
            while( cursor < end )
            {
                const char* word;

                while( cursor < end && isspace((unsigned char)*cursor) )
                    cursor++;
                word = cursor;
                while( cursor < end && !isspace((unsigned char)*cursor) )
                    cursor++;
                if( cursor == word )
                    break;
                group->tables = RSCACHE_REALLOC(
                    group->tables, (size_t)(group->table_count + 1) * sizeof(*group->tables));
                assert(group->tables);
                group->tables[group->table_count++] = pr_strndup(word, (size_t)(cursor - word));
            }
            if( group->table_count == 0 )
                return pr_fail(err, err_size, "%s line %d: `@` names no table", index->pack,
                               line_no);
            for( int t = 0; t < group->table_count; t++ )
            {
                const char* table = group->tables[t];

                if( !pr_ends_with(table, ".compack") )
                    return pr_fail(err, err_size, "%s line %d: %s is not a .compack table",
                                   index->pack, line_no, table);
                if( !server && pr_ends_with(table, ".server.compack") )
                    return pr_fail(err, err_size,
                                   "%s line %d: the client cache cannot hold %s's server-only "
                                   "records",
                                   index->pack, line_no, table);
            }
        }
    }
    return 1;
}

/* ---- namespaces --------------------------------------------------------- */

struct pr_entry
{
    char* name;
    uint32_t id;
    uint8_t server_only;
    int table;
};

static int
pr_entry_by_name(
    const void* a,
    const void* b)
{
    return strcmp(((const struct pr_entry*)a)->name, ((const struct pr_entry*)b)->name);
}

static const struct RSCache_PackRevGroup* g_pr_sort_group;

static int
pr_index_by_id(
    const void* a,
    const void* b)
{
    uint32_t x = g_pr_sort_group->names[*(const int*)a].id;
    uint32_t y = g_pr_sort_group->names[*(const int*)b].id;

    return x < y ? -1 : x > y ? 1 : 0;
}

struct pr_state_row
{
    const char* name;
    size_t name_length;
    uint32_t id;
};

static int
pr_state_by_name(
    const void* a,
    const void* b)
{
    const struct pr_state_row* x = a;
    const struct pr_state_row* y = b;
    size_t n = x->name_length < y->name_length ? x->name_length : y->name_length;
    int c = memcmp(x->name, y->name, n);

    if( c )
        return c;
    return x->name_length < y->name_length ? -1 : x->name_length > y->name_length ? 1 : 0;
}

int
RSCache_PackRevBuildNames(
    struct RSCache_PackRevGroup* group,
    const char* const* texts,
    const size_t* lengths,
    const char* state,
    size_t state_length,
    char* err,
    size_t err_size)
{
    struct pr_entry* entries = NULL;
    int count = 0;
    int capacity = 0;
    struct pr_state_row* rows = NULL;
    int row_count = 0;
    uint32_t next_server = RSCACHE_PACKREV_SERVER_BASE;
    int ok = 1;

    assert(group);
    assert(group->table_count > 0);
    assert(texts);
    assert(lengths);
    assert(group->name_count == 0);

    for( int t = 0; t < group->table_count && ok; t++ )
    {
        int server_only = pr_ends_with(group->tables[t], ".server.compack");
        size_t at = 0;
        int line_no = 0;
        const char* line;
        size_t line_length;

        assert(texts[t]);
        while( ok && pr_next_line(texts[t], lengths[t], &at, &line, &line_length, &line_no) )
        {
            const char* key;
            const char* value;
            size_t key_length;
            size_t value_length;
            uint32_t id = 0;
            const char* name;
            size_t name_length;

            if( line_length == 0 )
                continue;
            if( server_only )
            {
                if( memchr(line, '=', line_length) )
                {
                    ok = pr_fail(err, err_size,
                                 "%s line %d: a .server.compack is names only; the build gives "
                                 "them ids ('%.*s')",
                                 group->tables[t], line_no, (int)line_length, line);
                    break;
                }
                name = line;
                name_length = line_length;
            }
            else
            {
                if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) ||
                    !pr_parse_u32(key, key_length, &id) || value_length == 0 )
                {
                    ok = pr_fail(err, err_size, "%s line %d: want `<id>=<name>`, got '%.*s'",
                                 group->tables[t], line_no, (int)line_length, line);
                    break;
                }
                if( id >= RSCACHE_PACKREV_SERVER_BASE )
                {
                    ok = pr_fail(err, err_size,
                                 "%s line %d: id %u is in the server band; a client name "
                                 "table's ids are the cache's",
                                 group->tables[t], line_no, id);
                    break;
                }
                name = value;
                name_length = value_length;
            }
            for( size_t i = 0; i < name_length; i++ )
            {
                if( isspace((unsigned char)name[i]) )
                {
                    ok = pr_fail(err, err_size, "%s line %d: a name has no spaces ('%.*s')",
                                 group->tables[t], line_no, (int)name_length, name);
                    break;
                }
            }
            if( !ok )
                break;
            if( count == capacity )
            {
                capacity = capacity ? capacity * 2 : 256;
                entries = RSCACHE_REALLOC(entries, (size_t)capacity * sizeof(*entries));
                assert(entries);
            }
            entries[count].name = pr_strndup(name, name_length);
            entries[count].id = id;
            entries[count].server_only = (uint8_t)server_only;
            entries[count].table = t;
            count++;
        }
    }

    if( ok && count > 1 )
    {
        qsort(entries, (size_t)count, sizeof(*entries), pr_entry_by_name);
        for( int i = 1; i < count; i++ )
        {
            if( strcmp(entries[i - 1].name, entries[i].name) == 0 )
            {
                ok = pr_fail(err, err_size, "group %s: '%s' is in %s and in %s: one namespace",
                             group->name, entries[i].name, group->tables[entries[i - 1].table],
                             group->tables[entries[i].table]);
                break;
            }
        }
    }

    /* The build state's ids: a name keeps the id it had. */
    if( ok && state )
    {
        size_t at = 0;
        int line_no = 0;
        const char* line;
        size_t line_length;

        while( pr_next_line(state, state_length, &at, &line, &line_length, &line_no) )
        {
            const char* key;
            const char* value;
            size_t key_length;
            size_t value_length;
            uint32_t id;

            if( line_length == 0 )
                continue;
            if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) ||
                !pr_parse_u32(value, value_length, &id) || id < RSCACHE_PACKREV_SERVER_BASE ||
                key_length == 0 )
            {
                ok = pr_fail(err, err_size, "build state line %d: want `<name>=<band id>`, got "
                             "'%.*s'", line_no, (int)line_length, line);
                break;
            }
            rows = RSCACHE_REALLOC(rows, (size_t)(row_count + 1) * sizeof(*rows));
            assert(rows);
            rows[row_count].name = key;
            rows[row_count].name_length = key_length;
            rows[row_count].id = id;
            row_count++;
        }
        if( ok && row_count > 1 )
            qsort(rows, (size_t)row_count, sizeof(*rows), pr_state_by_name);
    }

    if( ok )
    {
        int compack_dup = -1;

        /* Pass 1: names the state knows keep their ids, unless another name
         * already holds it (a state edited by hand). */
        for( int i = 0; i < count; i++ )
        {
            struct pr_state_row probe;
            struct pr_state_row* hit;

            entries[i].id = entries[i].server_only ? 0 : entries[i].id;
            if( !entries[i].server_only || row_count == 0 )
                continue;
            probe.name = entries[i].name;
            probe.name_length = strlen(entries[i].name);
            hit = bsearch(&probe, rows, (size_t)row_count, sizeof(*rows), pr_state_by_name);
            if( !hit )
                continue;
            {
                int dup = 0;

                for( int j = 0; j < i && !dup; j++ )
                    dup = entries[j].server_only && entries[j].id == hit->id;
                if( dup )
                    continue;
            }
            entries[i].id = hit->id;
            if( hit->id + 1 > next_server )
                next_server = hit->id + 1;
        }
        /* Every id the old state handed out stays spent, even a removed
         * name's, so a running world never sees an id mean a second name. */
        for( int r = 0; r < row_count; r++ )
        {
            if( rows[r].id + 1 > next_server )
                next_server = rows[r].id + 1;
        }
        /* Pass 2: the rest, in name order. */
        for( int i = 0; i < count; i++ )
        {
            if( entries[i].server_only && entries[i].id == 0 )
                entries[i].id = next_server++;
        }

        group->names = RSCACHE_CALLOC((size_t)(count > 0 ? count : 1), sizeof(*group->names));
        group->by_id = RSCACHE_CALLOC((size_t)(count > 0 ? count : 1), sizeof(*group->by_id));
        assert(group->names);
        assert(group->by_id);
        for( int i = 0; i < count; i++ )
        {
            group->names[i].name = entries[i].name;
            group->names[i].id = entries[i].id;
            group->names[i].server_only = entries[i].server_only;
            group->by_id[i] = i;
            entries[i].name = NULL;
        }
        group->name_count = count;
        g_pr_sort_group = group;
        qsort(group->by_id, (size_t)count, sizeof(*group->by_id), pr_index_by_id);
        g_pr_sort_group = NULL;
        for( int i = 1; i < count; i++ )
        {
            if( group->names[group->by_id[i - 1]].id == group->names[group->by_id[i]].id )
            {
                compack_dup = i;
                break;
            }
        }
        if( compack_dup >= 0 )
        {
            const struct RSCache_PackRevName* a = &group->names[group->by_id[compack_dup - 1]];
            const struct RSCache_PackRevName* b = &group->names[group->by_id[compack_dup]];

            ok = pr_fail(err, err_size, "group %s: id %u is both '%s' and '%s'", group->name,
                         a->id, a->name, b->name);
        }
    }

    for( int i = 0; i < count; i++ )
        RSCACHE_FREE(entries[i].name);
    RSCACHE_FREE(entries);
    RSCACHE_FREE(rows);
    return ok;
}

const struct RSCache_PackRevName*
RSCache_PackRevNameFind(
    const struct RSCache_PackRevGroup* group,
    const char* name)
{
    int lo = 0;
    int hi;

    assert(group);
    assert(name);
    hi = group->name_count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(group->names[mid].name, name);

        if( c == 0 )
            return &group->names[mid];
        if( c < 0 )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

const struct RSCache_PackRevName*
RSCache_PackRevIdFind(
    const struct RSCache_PackRevGroup* group,
    uint32_t id)
{
    int lo = 0;
    int hi;

    assert(group);
    hi = group->name_count - 1;
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;
        uint32_t at = group->names[group->by_id[mid]].id;

        if( at == id )
            return &group->names[group->by_id[mid]];
        if( at < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

char*
RSCache_PackRevStateWrite(
    const struct RSCache_PackRevGroup* group,
    size_t* out_length)
{
    size_t size = 128;
    size_t used = 0;
    char* text;

    assert(group);
    assert(out_length);
    for( int i = 0; i < group->name_count; i++ )
        size += strlen(group->names[i].name) + 16;
    text = RSCACHE_MALLOC(size);
    assert(text);
    used += (size_t)snprintf(text + used, size - used,
                             "; build state: the server ids of group %s (rscache_packrevconfig.h)\n",
                             group->name);
    for( int i = 0; i < group->name_count; i++ )
    {
        const struct RSCache_PackRevName* name = &group->names[group->by_id[i]];

        if( !name->server_only )
            continue;
        used += (size_t)snprintf(text + used, size - used, "%s=%" PRIu32 "\n", name->name,
                                 name->id);
    }
    *out_length = used;
    return text;
}

void
RSCache_PackRevStateFree(char* state)
{
    RSCACHE_FREE(state);
}

/* ---- lookups ------------------------------------------------------------ */

struct RSCache_PackRevIndex*
RSCache_PackRevIndexFind(
    struct RSCache_PackRevConfig* config,
    enum RSCache_PackRevOutput output,
    uint32_t id)
{
    struct RSCache_PackRevLayout* layout;

    assert(config);
    assert(output >= 0 && output < RSCACHE_PACKREV_OUTPUTS);
    layout = &config->outputs[output];
    for( int i = 0; i < layout->index_count; i++ )
    {
        if( layout->indexes[i].id == id )
            return &layout->indexes[i];
    }
    return NULL;
}

struct RSCache_PackRevGroup*
RSCache_PackRevGroupFind(
    struct RSCache_PackRevIndex* index,
    uint32_t id)
{
    assert(index);
    for( int i = 0; i < index->group_count; i++ )
    {
        if( index->groups[i].id == id )
            return &index->groups[i];
    }
    return NULL;
}

struct RSCache_PackRevGroup*
RSCache_PackRevGroupNamed(
    struct RSCache_PackRevIndex* index,
    const char* name)
{
    assert(index);
    assert(name);
    for( int i = 0; i < index->group_count; i++ )
    {
        if( strcmp(index->groups[i].name, name) == 0 )
            return &index->groups[i];
    }
    return NULL;
}

/* ---- loading from disk -------------------------------------------------- */

/* `path` whole, NUL-terminated, into an allocation; NULL when it cannot be
 * read (the caller says which file). */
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
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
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
pr_hash_named(
    uint64_t* hash,
    const char* name,
    const char* data,
    size_t length)
{
    pr_hash(hash, name, strlen(name) + 1);
    pr_hash(hash, data, length);
    pr_hash(hash, "\0", 1);
}

static int
pr_load_group(
    struct RSCache_PackRevConfig* config,
    const struct RSCache_PackRevIndex* index,
    struct RSCache_PackRevGroup* group,
    const char* state_dir,
    char* err,
    size_t err_size)
{
    char** texts = RSCACHE_CALLOC((size_t)group->table_count, sizeof(*texts));
    size_t* lengths = RSCACHE_CALLOC((size_t)group->table_count, sizeof(*lengths));
    char* state = NULL;
    size_t state_length = 0;
    char path[4096];
    int ok = 1;

    assert(texts);
    assert(lengths);
    for( int t = 0; t < group->table_count && ok; t++ )
    {
        snprintf(path, sizeof(path), "%s/%s", config->dir, group->tables[t]);
        texts[t] = pr_read_file(path, &lengths[t]);
        if( !texts[t] )
            ok = pr_fail(err, err_size, "%s (group %s of %s): cannot read it", path, group->name,
                         index->pack);
        else
            pr_hash_named(&config->hash, group->tables[t], texts[t], lengths[t]);
    }
    if( ok && state_dir )
    {
        snprintf(path, sizeof(path), "%s/%u.%u.ids", state_dir, index->id, group->id);
        state = pr_read_file(path, &state_length); /* absent: a clean build */
    }
    if( ok )
        ok = RSCache_PackRevBuildNames(group, (const char* const*)texts, lengths, state,
                                       state_length, err, err_size);
    for( int t = 0; t < group->table_count; t++ )
        RSCACHE_FREE(texts[t]);
    RSCACHE_FREE(texts);
    RSCACHE_FREE(lengths);
    RSCACHE_FREE(state);
    return ok;
}

int
RSCache_PackRevLoad(
    const char* path,
    const char* state_dir,
    struct RSCache_PackRevConfig* out,
    char* err,
    size_t err_size)
{
    char* text;
    size_t length = 0;
    char dir[4096];
    const char* slash;
    int ok;

    assert(path);
    assert(out);
    slash = strrchr(path, '/');
    if( slash )
        snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path), path);
    else
        snprintf(dir, sizeof(dir), ".");
    text = pr_read_file(path, &length);
    if( !text )
    {
        memset(out, 0, sizeof(*out));
        return pr_fail(err, err_size, "%s: cannot read it (%s)", path, strerror(errno));
    }
    ok = RSCache_PackRevParse(text, length, dir, out, err, err_size);
    out->hash = 0xcbf29ce484222325ull;
    pr_hash_named(&out->hash, "pack_revconfig", text, length);
    RSCACHE_FREE(text);

    for( int o = 0; o < RSCACHE_PACKREV_OUTPUTS && ok; o++ )
    {
        struct RSCache_PackRevLayout* layout = &out->outputs[o];

        uint8_t side = (uint8_t)o;

        pr_hash(&out->hash, &side, 1);
        for( int i = 0; i < layout->index_count && ok; i++ )
        {
            struct RSCache_PackRevIndex* index = &layout->indexes[i];
            char pack_path[4096];
            char* pack;
            size_t pack_length = 0;

            snprintf(pack_path, sizeof(pack_path), "%s/%s", out->dir, index->pack);
            pack = pr_read_file(pack_path, &pack_length);
            if( !pack )
            {
                ok = pr_fail(err, err_size, "%s (index %u of [dat2_pack:%s]): cannot read it",
                             pack_path, index->id, o == RSCACHE_PACKREV_CLIENT ? "client" : "server");
                break;
            }
            pr_hash_named(&out->hash, index->pack, pack, pack_length);
            ok = RSCache_PackRevParsePack(pack, pack_length, o == RSCACHE_PACKREV_SERVER, index,
                                          err, err_size);
            RSCACHE_FREE(pack);
            for( int g = 0; g < index->group_count && ok; g++ )
            {
                if( index->groups[g].table_count > 0 )
                    ok = pr_load_group(out, index, &index->groups[g], state_dir, err, err_size);
            }
        }
    }
    return ok;
}

/* ---- the stamp ---------------------------------------------------------- */

int
RSCache_PackStampWrite(
    const struct RSCache_PackStamp* stamp,
    char* out,
    size_t out_size)
{
    assert(stamp);
    assert(out);
    return snprintf(out, out_size,
                    "; the build these caches belong to (rscache_packrevconfig.h)\n"
                    "revconfig_hash = %016" PRIx64 "\n"
                    "client_master_crc = %08" PRIx32 "\n",
                    stamp->revconfig_hash, stamp->client_master_crc);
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
    int have_hash = 0;
    int have_crc = 0;

    assert(text);
    assert(out);
    memset(out, 0, sizeof(*out));
    while( pr_next_line(text, length, &at, &line, &line_length, &line_no) )
    {
        const char* key;
        const char* value;
        size_t key_length;
        size_t value_length;
        char hex[24];
        char* end = NULL;

        if( line_length == 0 )
            continue;
        if( !pr_split(line, line_length, &key, &key_length, &value, &value_length) ||
            value_length == 0 || value_length >= sizeof(hex) )
            return 0;
        memcpy(hex, value, value_length);
        hex[value_length] = '\0';
        for( size_t i = 0; i < value_length; i++ )
        {
            if( !isxdigit((unsigned char)hex[i]) )
                return 0;
        }
        if( key_length == 14 && memcmp(key, "revconfig_hash", 14) == 0 && value_length == 16 )
        {
            out->revconfig_hash = (uint64_t)strtoull(hex, &end, 16);
            have_hash = 1;
        }
        else if( key_length == 17 && memcmp(key, "client_master_crc", 17) == 0 &&
                 value_length == 8 )
        {
            out->client_master_crc = (uint32_t)strtoul(hex, &end, 16);
            have_crc = 1;
        }
        else
            return 0;
    }
    return have_hash && have_crc;
}

int
RSCache_PackStampMatch(
    const struct RSCache_PackStamp* a,
    const struct RSCache_PackStamp* b)
{
    assert(a);
    assert(b);
    return a->revconfig_hash == b->revconfig_hash && a->client_master_crc == b->client_master_crc;
}

uint32_t
RSCache_PackStampMasterCrc(
    const uint8_t* container,
    size_t length)
{
    assert(container);
    return RSCache_Crc32Buffer(container, length);
}
