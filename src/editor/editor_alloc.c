#include "editor_alloc.h"

#include "editor_cfg.h"
#include "editor_worldfile.h"

#include "mem/torirs_mem.h"
#include "rscache_nameids.h"
#include "torirsserver/torirs_server.h"

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- name -> id ----------------------------------------------------------- */

static uint32_t
hash_bytes(
    const char* name,
    size_t length)
{
    uint32_t hash = 2166136261u;

    for( size_t i = 0; i < length; i++ )
    {
        hash ^= (unsigned char)name[i];
        hash *= 16777619u;
    }
    return hash;
}

static int
names_slot(
    const struct Editor_AllocNames* map,
    const char* name,
    size_t length)
{
    uint32_t mask = (uint32_t)map->capacity - 1;
    uint32_t at = hash_bytes(name, length) & mask;

    while( map->names[at] )
    {
        if( strlen(map->names[at]) == length && memcmp(map->names[at], name, length) == 0 )
            return (int)at;
        at = (at + 1) & mask;
    }
    return (int)at;
}

static void
names_grow(struct Editor_AllocNames* map)
{
    struct Editor_AllocNames next;

    next.capacity = map->capacity ? map->capacity * 2 : 1024;
    next.count = 0;
    next.names = ToriMem_Calloc(ToriMem_Editor(), (size_t)next.capacity, sizeof(*next.names));
    next.spellings =
        ToriMem_Calloc(ToriMem_Editor(), (size_t)next.capacity, sizeof(*next.spellings));
    next.ids = ToriMem_Calloc(ToriMem_Editor(), (size_t)next.capacity, sizeof(*next.ids));
    assert(next.names);
    assert(next.spellings);
    assert(next.ids);
    for( int i = 0; i < map->capacity; i++ )
    {
        if( map->names[i] )
        {
            int slot = names_slot(&next, map->names[i], strlen(map->names[i]));
            next.names[slot] = map->names[i];
            next.spellings[slot] = map->spellings[i];
            next.ids[slot] = map->ids[i];
            next.count++;
        }
    }
    ToriMem_Free(ToriMem_Editor(), map->names);
    ToriMem_Free(ToriMem_Editor(), map->spellings);
    ToriMem_Free(ToriMem_Editor(), map->ids);
    *map = next;
}

/** Bind `name` (length bytes) unless it is bound (the first binding wins).
 *  `spelling` (may be NULL) is kept beside a new binding. Returns 1 when the
 *  name was new. */
static int
names_put_spelled(
    struct Editor_AllocNames* map,
    const char* name,
    size_t length,
    int64_t id,
    const char* spelling,
    size_t spelling_length)
{
    int slot;

    if( (map->count + 1) * 10 >= map->capacity * 7 )
        names_grow(map);
    slot = names_slot(map, name, length);
    if( map->names[slot] )
        return 0;
    map->names[slot] = ToriMem_Alloc(ToriMem_Editor(), length + 1);
    assert(map->names[slot]);
    memcpy(map->names[slot], name, length);
    map->names[slot][length] = '\0';
    if( spelling )
    {
        map->spellings[slot] = ToriMem_Alloc(ToriMem_Editor(), spelling_length + 1);
        assert(map->spellings[slot]);
        memcpy(map->spellings[slot], spelling, spelling_length);
        map->spellings[slot][spelling_length] = '\0';
    }
    map->ids[slot] = id;
    map->count++;
    return 1;
}

static int
names_put(
    struct Editor_AllocNames* map,
    const char* name,
    size_t length,
    int64_t id)
{
    return names_put_spelled(map, name, length, id, NULL, 0);
}

/** 1 when `name` is bound: its id, and its spelling (the stored spelling
 *  when there is one, else the name). */
static int
names_get(
    const struct Editor_AllocNames* map,
    const char* name,
    size_t length,
    int64_t* out_id,
    const char** out_spelling)
{
    int slot;

    if( map->capacity == 0 )
        return 0;
    slot = names_slot(map, name, length);
    if( !map->names[slot] )
        return 0;
    *out_id = map->ids[slot];
    *out_spelling = map->spellings[slot] ? map->spellings[slot] : map->names[slot];
    return 1;
}

static void
names_free(struct Editor_AllocNames* map)
{
    for( int i = 0; i < map->capacity; i++ )
    {
        ToriMem_Free(ToriMem_Editor(), map->names[i]);
        ToriMem_Free(ToriMem_Editor(), map->spellings[i]);
    }
    ToriMem_Free(ToriMem_Editor(), map->names);
    ToriMem_Free(ToriMem_Editor(), map->spellings);
    ToriMem_Free(ToriMem_Editor(), map->ids);
    memset(map, 0, sizeof(*map));
}

/* ---- state -------------------------------------------------------------------- */

/** A var's kind as its name spells it (docs/PACK_REVCONFIG.md, "Names, not
 *  ids, on disk"); ours add `torirs_` after it. */
static const char*
var_prefix(const char* ns)
{
    if( strcmp(ns, "varp") == 0 )
        return "varp_";
    if( strcmp(ns, "varbit") == 0 )
        return "varbit_";
    if( strcmp(ns, "varc") == 0 )
        return "varc_";
    return "";
}

#define VAR_OURS "torirs_"

/** The namespaces whose member index is a pack, not a compack. */
static int
non_config(const char* ns)
{
    return strcmp(ns, "3_interfaces") == 0 || strcmp(ns, "component") == 0
           || strcmp(ns, "stat") == 0 || strcmp(ns, "category") == 0;
}

static void
state_init(
    struct Editor_AllocNs* state,
    const char* ns)
{
    assert(strlen(ns) < sizeof(state->ns));

    memset(state, 0, sizeof(*state));
    snprintf(state->ns, sizeof(state->ns), "%s", ns);
    snprintf(state->prefix, sizeof(state->prefix), "%s", var_prefix(ns));
    state->not_allocatable = strcmp(ns, "component") == 0;
    state->ceiling = strcmp(ns, "varp") == 0 ? (int64_t)TORIRSSERVER_VARP_COUNT : 0;
    state->index_high = -1;
    state->high_water = -1;
}

/** Drop what the rule computed (the tables' names and the counts). */
static void
numbering_free(struct Editor_AllocNs* state)
{
    names_free(&state->tables);
    names_free(&state->bare);
    state->valid = 0;
    state->error[0] = '\0';
    state->high_water = -1;
    state->server_base = 0;
    state->root_unpinned = 0;
}

void
Editor_AllocNsFree(struct Editor_AllocNs* state)
{
    if( !state )
        return;
    numbering_free(state);
    names_free(&state->members);
    for( int i = 0; i < state->table_count; i++ )
        ToriMem_Free(ToriMem_Editor(), state->table_text[i]);
    ToriMem_Free(ToriMem_Editor(), state->table_text);
    ToriMem_Free(ToriMem_Editor(), state->content_dir);
    ToriMem_Free(ToriMem_Editor(), state->index_text);
    ToriMem_Free(ToriMem_Editor(), state->table_length);
    memset(state, 0, sizeof(*state));
}

/** `<prefix>[torirs_]<rest>`, a var's full name: the offset of rest, or 0. */
static size_t
prefixed_rest(
    const struct Editor_AllocNs* state,
    const char* name,
    size_t length)
{
    size_t prefix_length = strlen(state->prefix);
    size_t at;

    if( prefix_length == 0 || length <= prefix_length
        || memcmp(name, state->prefix, prefix_length) != 0 )
        return 0;
    at = prefix_length;
    if( length - at > strlen(VAR_OURS) && memcmp(name + at, VAR_OURS, strlen(VAR_OURS)) == 0 )
        at += strlen(VAR_OURS);
    return at < length ? at : 0;
}

static void
note_bare(
    struct Editor_AllocNs* state,
    const char* name,
    size_t length,
    int64_t id)
{
    size_t rest = prefixed_rest(state, name, length);

    if( rest )
        names_put_spelled(&state->bare, name + rest, length - rest, id, name, length);
}

/* ---- reading tables --------------------------------------------------------- */

/**
 * One table line, read exactly as rscache_nameids.c reads it: leading spaces
 * and tabs and trailing whitespace go; `//`, `#` and `;` start a comment
 * line; the first space or tab ends the line; then `id=name` (all digits
 * before the first '=', something after it) or `name`. Returns 0 for a blank
 * or comment line, 1 pinned (`*out_id`), 2 unpinned, -1 malformed;
 * [*out_name, *out_name + *out_length) is the name.
 */
static int
parse_line(
    const char* text,
    size_t start,
    size_t end,
    int64_t* out_id,
    const char** out_name,
    size_t* out_length)
{
    const char* equals;
    size_t cut;

    while( start < end && (text[start] == ' ' || text[start] == '\t') )
        start++;
    while( end > start
           && (text[end - 1] == '\n' || text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '\t') )
        end--;
    if( start == end || (end - start >= 2 && text[start] == '/' && text[start + 1] == '/') || text[start] == '#'
        || text[start] == ';' )
        return 0;
    for( cut = start; cut < end; cut++ )
    {
        if( text[cut] == ' ' || text[cut] == '\t' )
        {
            end = cut;
            break;
        }
    }
    equals = memchr(text + start, '=', end - start);
    if( !equals )
    {
        *out_name = text + start;
        *out_length = end - start;
        return 2;
    }
    if( equals == text + start || equals + 1 == text + end )
        return -1;
    {
        int64_t id = 0;

        for( const char* d = text + start; d < equals; d++ )
        {
            if( *d < '0' || *d > '9' )
                return -1;
            if( id < INT64_MAX / 10 - 10 )
                id = id * 10 + (*d - '0');
        }
        *out_id = id;
    }
    *out_name = equals + 1;
    *out_length = (size_t)(text + end - (equals + 1));
    return 1;
}

/** Calls `line(state, user, text, start, end, number)` for every line (no
 *  newline), `number` 1-based; stops at the first 0. Returns 0 then. */
static int
each_line(
    struct Editor_AllocNs* state,
    void* user,
    const char* text,
    size_t length,
    int (*line)(struct Editor_AllocNs*, void*, const char*, size_t, size_t, int))
{
    size_t at = 0;
    int number = 0;

    while( at < length )
    {
        const char* newline = memchr(text + at, '\n', length - at);
        size_t stop = newline ? (size_t)(newline - text) : length;

        number++;
        if( !line(state, user, text, at, stop, number) )
            return 0;
        at = newline ? stop + 1 : length;
    }
    return 1;
}

/** A member index line: its name is bound and, for a compack (`user`
 *  non-NULL: the loader's high-water reads compacks only), its id raises the
 *  mark. */
static int
member_line(
    struct Editor_AllocNs* state,
    void* user,
    const char* text,
    size_t start,
    size_t end,
    int number)
{
    int64_t id = -1;
    const char* name;
    size_t length;

    (void)number;
    if( parse_line(text, start, end, &id, &name, &length) != 1 )
        return 1;
    if( user && id > state->index_high )
        state->index_high = id;
    if( names_put(&state->members, name, length, id) )
        note_bare(state, name, length, id);
    return 1;
}

/* ---- the tree ------------------------------------------------------------------ */

static char*
read_file(
    const char* path,
    size_t* out_length)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* data;

    *out_length = 0;
    if( !f )
        return NULL;
    if( fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 )
    {
        fclose(f);
        return NULL;
    }
    rewind(f);
    data = ToriMem_Alloc(ToriMem_Editor(), (size_t)size + 1);
    assert(data);
    if( size > 0 && fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        fclose(f);
        ToriMem_Free(ToriMem_Editor(), data);
        return NULL;
    }
    fclose(f);
    data[size] = '\0';
    *out_length = (size_t)size;
    return data;
}

/** Feed a member index from `text` when it is given (an open document's
 *  current text; text NULL = absent), else from the file at `path`.
 *  `counts`: its ids raise the mark (a compack). */
static void
feed_members(
    struct Editor_AllocNs* state,
    const char* path,
    const struct Editor_AllocText* text,
    int counts)
{
    void* user = counts ? state : NULL;
    size_t length;
    char* data;

    /* null-sentinel: no text: read the file */
    if( text )
    {
        if( text->text && text->length > 0 )
            each_line(state, user, text->text, text->length, member_line);
        return;
    }
    data = read_file(path, &length);
    if( !data )
        return; /* an absent index is an empty one */
    each_line(state, user, data, length, member_line);
    ToriMem_Free(ToriMem_Editor(), data);
}

/** A tree's member indexes for `ns`: the compack, whose ids are the mark,
 *  and for a non-config namespace its `<pack_dir>/<ns>.pack` (the content
 *  tree's pack/<rev>/), whose names are bound but whose ids
 *  the loader does not count. `index_text` stands for the namespace's own
 *  index (Editor_AllocDocKey "index"). */
static void
feed_tree_members(
    struct Editor_AllocNs* state,
    const char* tree,
    const char* pack_dir,
    const char* ns,
    const struct Editor_AllocText* index_text)
{
    char path[4600];

    snprintf(path, sizeof(path), "%s/configs/%s/all.%s.compack", tree, state->tree_rev, ns);
    if( non_config(ns) )
    {
        feed_members(state, path, NULL, 1);
        snprintf(path, sizeof(path), "%s/%s.pack", pack_dir, ns);
        feed_members(state, path, index_text, 0);
    }
    else
        feed_members(state, path, index_text, 1);
}

/** Every world's own table of `ns` (configs/<world>/<ns>.names, in a folder
 *  a `.revision` file marks): its pins are ids that world's client ships, so
 *  they bind their names and raise the mark like a member index. A record
 *  the tree adds for its own client must never take one (the torirs
 *  world's loc 65475 was handed to a Copy to new before this). */
static void
feed_world_tables(
    struct Editor_AllocNs* state,
    const char* content_dir,
    const char* ns)
{
    char configs[4400];
    DIR* dir;
    struct dirent* entry;

    snprintf(configs, sizeof(configs), "%s/configs", content_dir);
    dir = opendir(configs);
    if( !dir )
        return; /* a tree with no configs/ has no world */
    while( (entry = readdir(dir)) != NULL )
    {
        char path[4800];
        struct stat st;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s/.revision", configs, entry->d_name);
        if( stat(path, &st) != 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s/%s.names", configs, entry->d_name, ns);
        feed_members(state, path, NULL, 1);
    }
    closedir(dir);
}

/** Append a table: `text` (copied) when given, else the file at `path`. */
static void
add_table(
    struct Editor_AllocNs* state,
    const char* path,
    const struct Editor_AllocText* text)
{
    char* data = NULL;
    size_t length = 0;

    /* null-sentinel: no text: read the file */
    if( text )
    {
        length = text->text ? text->length : 0;
        data = ToriMem_Alloc(ToriMem_Editor(), length + 1);
        assert(data);
        if( length > 0 )
            memcpy(data, text->text, length);
        data[length] = '\0';
    }
    else
    {
        data = read_file(path, &length);
        if( !data )
        {
            data = ToriMem_Alloc(ToriMem_Editor(), 1);
            assert(data);
            data[0] = '\0';
        }
    }
    state->table_text = ToriMem_Realloc(
        ToriMem_Editor(), state->table_text, sizeof(*state->table_text) * (size_t)(state->table_count + 1));
    state->table_length = ToriMem_Realloc(
        ToriMem_Editor(), state->table_length, sizeof(*state->table_length) * (size_t)(state->table_count + 1));
    assert(state->table_text);
    assert(state->table_length);
    state->table_text[state->table_count] = data;
    state->table_length[state->table_count] = length;
    state->table_count++;
}

/* ---- the rule ------------------------------------------------------------------- */

/** Number the tables by the loader itself (RSCache_NameIdsLoadOverlay over
 *  the state's root table and member index): fills `tables`, `bare`, the
 *  mark, the base and root_unpinned. 0 when a table is malformed or binds a
 *  name two ways (`error`). */
static int
renumber(struct Editor_AllocNs* state)
{
    struct RSCache_NameIdsText texts[2];
    char names_path[192];
    char index_path[160];
    struct RSCache_NameIds ids;
    int count = 0;

    assert(state->content_dir);
    assert(state->table_count > 0);
    numbering_free(state);
    snprintf(names_path, sizeof(names_path), "pack/%s/%s.names", state->tree_rev, state->ns);
    texts[count].path = names_path;
    texts[count].text = state->table_text[0];
    texts[count].length = state->table_length[0];
    count++;
    /* A config namespace's open member index is its compack, which the
     * loader's mark reads; a non-config one's is pack/<rev>/<ns>.pack, which only
     * binds names (feed_tree_members). */
    if( state->has_index_text && !non_config(state->ns) )
    {
        snprintf(index_path, sizeof(index_path), "configs/%s/all.%s.compack", state->tree_rev, state->ns);
        texts[count].path = index_path;
        texts[count].text = state->index_text;
        texts[count].length = state->index_length;
        count++;
    }
    if( !RSCache_NameIdsLoadOverlay(
            state->content_dir, state->ns, NULL, texts, count, &ids, state->error, (int)sizeof(state->error)) )
        return 0;
    state->high_water = ids.high_water;
    state->server_base = (int64_t)ids.server_base;
    for( int i = 0; i < ids.count; i++ )
    {
        const struct RSCache_NameId* row = &ids.rows[i];
        size_t const length = strlen(row->name);

        if( row->repeat )
            continue;
        /* First met in the root's table and pinned nowhere (a pin is below
         * the band): a bare name appended to it numbers after these. */
        if( !row->world && (int64_t)row->id >= state->server_base )
            state->root_unpinned++;
        names_put(&state->tables, row->name, length, (int64_t)row->id);
        note_bare(state, row->name, length, (int64_t)row->id);
    }
    RSCache_NameIdsFree(&ids);
    /* The member indexes' prefixed names, after the tables' (the first
     * binding of a rest wins, the tables' first). */
    for( int i = 0; i < state->members.capacity; i++ )
        if( state->members.names[i] )
            note_bare(state, state->members.names[i], strlen(state->members.names[i]), state->members.ids[i]);
    state->valid = 1;
    return 1;
}

int
Editor_AllocNsLoad(
    struct Editor_AllocNs* state,
    const char* content_dir,
    const char* ns)
{
    return Editor_AllocNsLoadWith(state, content_dir, ns, NULL, NULL);
}

int
Editor_AllocNsLoadWith(
    struct Editor_AllocNs* state,
    const char* content_dir,
    const char* ns,
    const struct Editor_AllocText* index_text,
    const struct Editor_AllocText* names_text)
{
    char path[4096];
    struct stat st;

    assert(state);
    assert(content_dir);
    assert(ns);

    state_init(state, ns);
    if( stat(content_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        snprintf(state->error, sizeof(state->error), "%s: not a content folder", content_dir);
        return 0;
    }
    {
        size_t const length = strlen(content_dir);

        state->content_dir = ToriMem_Alloc(ToriMem_Editor(), length + 1);
        assert(state->content_dir);
        memcpy(state->content_dir, content_dir, length + 1);
    }
    if( !RSCache_TreeRev(content_dir, state->tree_rev, sizeof(state->tree_rev)) )
    {
        snprintf(state->error, sizeof(state->error),
                 "%s/meta.ini names no [cache] rev_name: the tree's tables are in pack/<rev_name>/", content_dir);
        return 0;
    }
    /* null-sentinel: no index text: the loader reads the file */
    if( index_text )
    {
        state->index_length = index_text->text ? index_text->length : 0;
        state->index_text = ToriMem_Alloc(ToriMem_Editor(), state->index_length + 1);
        assert(state->index_text);
        if( state->index_length > 0 )
            memcpy(state->index_text, index_text->text, state->index_length);
        state->index_text[state->index_length] = '\0';
        state->has_index_text = 1;
    }
    /* The mark: the cache's member index, then every world's pins. */
    snprintf(path, sizeof(path), "%s/pack/%s", content_dir, state->tree_rev);
    feed_tree_members(state, content_dir, path, ns, index_text);
    feed_world_tables(state, content_dir, ns);

    /* The tree's table, as the state numbers it (the loader reads every
     * world's pins from disk). */
    snprintf(path, sizeof(path), "%s/pack/%s/%s.names", content_dir, state->tree_rev, ns);
    add_table(state, path, names_text);
    return renumber(state);
}

/* ---- choosing ------------------------------------------------------------------- */

int
Editor_AllocNsLookup(
    const struct Editor_AllocNs* state,
    const char* name,
    int64_t* out_id,
    char* out_spelling,
    size_t spelling_size)
{
    size_t length;
    const char* spelling = NULL;
    int64_t id = -1;
    int found;

    assert(state);
    assert(name);

    length = strlen(name);
    found = names_get(&state->tables, name, length, &id, &spelling);
    if( !found )
        found = names_get(&state->members, name, length, &id, &spelling);
    /* A bare name some table holds prefixed is that var. */
    if( !found && state->prefix[0] )
        found = names_get(&state->bare, name, length, &id, &spelling);
    if( !found )
        return 0;
    if( out_id )
        *out_id = id;
    if( out_spelling )
        snprintf(out_spelling, spelling_size, "%s", spelling);
    return 1;
}

int64_t
Editor_AllocNsNextId(
    const struct Editor_AllocNs* state,
    enum Editor_AllocTarget target)
{
    assert(state);
    assert(state->valid);
    if( target == EDITOR_ALLOC_CLIENT )
        return state->high_water + 1;
    return state->server_base + state->root_unpinned;
}

static int
block_name_valid(const char* name)
{
    /* A `[block]` header's name: [A-Za-z0-9_+.-]+ (so never a comment, an
     * '=' or whitespace in a table line). */
    if( !name[0] )
        return 0;
    for( const char* at = name; *at; at++ )
    {
        if( !isalnum((unsigned char)*at) && *at != '_' && *at != '+' && *at != '.' && *at != '-' )
            return 0;
    }
    return 1;
}

/** Choose without recording. */
static enum Editor_AllocStatus
choose(
    struct Editor_AllocNs* state,
    enum Editor_AllocTarget target,
    const char* name,
    int64_t* out_id,
    char* out_name,
    size_t name_size)
{
    size_t rest;
    int written;

    if( state->not_allocatable || !state->valid )
        return EDITOR_ALLOC_REFUSED;
    if( !block_name_valid(name) )
        return EDITOR_ALLOC_BAD_NAME;

    if( Editor_AllocNsLookup(state, name, out_id, out_name, name_size) )
        return EDITOR_ALLOC_EXISTS;

    rest = prefixed_rest(state, name, strlen(name));
    /* A full name (`varp_torirs_x`): the name a table holds under its rest
     * is that var; otherwise it is taken as written. */
    if( rest && Editor_AllocNsLookup(state, name + rest, out_id, out_name, name_size) )
        return EDITOR_ALLOC_EXISTS;
    *out_id = Editor_AllocNsNextId(state, target);
    if( state->ceiling > 0 && *out_id >= state->ceiling )
    {
        /* Two ranges: a client-range varp below the server's varp array, a
         * server-only one (from server_base) within its server-only slots. */
        if( *out_id < state->server_base
            || *out_id - state->server_base >= (int64_t)TORIRSSERVER_VARP_SERVER_ONLY_MAX )
            return EDITOR_ALLOC_FULL;
    }
    if( rest || !state->prefix[0] )
        written = snprintf(out_name, name_size, "%s", name);
    else
        written = snprintf(out_name, name_size, "%s" VAR_OURS "%s", state->prefix, name);
    if( written < 0 || (size_t)written >= name_size || written + 1 > EDITOR_CMD_NAME_MAX )
        return EDITOR_ALLOC_BAD_NAME;
    return EDITOR_ALLOC_OK;
}

/** Append `bytes` to the state's copy of the root's table and renumber. */
static void
record(
    struct Editor_AllocNs* state,
    const char* bytes,
    size_t length)
{
    char* text;

    assert(state->table_count > 0);
    text = ToriMem_Realloc(ToriMem_Editor(), state->table_text[0], state->table_length[0] + length + 1);
    assert(text);
    memcpy(text + state->table_length[0], bytes, length);
    state->table_length[0] += length;
    text[state->table_length[0]] = '\0';
    state->table_text[0] = text;
    /* The tables were valid before and gained one well-formed line of a
     * name nobody binds: they still are. */
    if( !renumber(state) )
        assert(0 && "a coined name broke the name table");
}

/** The bytes of the coined line against the state's root table. */
static size_t
coined_line(
    const struct Editor_AllocNs* state,
    const struct Editor_AllocText* current,
    enum Editor_AllocTarget target,
    int64_t id,
    const char* name,
    char* out,
    size_t out_size)
{
    return Editor_AllocNamesAppend(state->ns, current, target == EDITOR_ALLOC_CLIENT ? id : -1, name, out, out_size);
}

enum Editor_AllocStatus
Editor_AllocNsCoin(
    struct Editor_AllocNs* state,
    enum Editor_AllocTarget target,
    const char* name,
    int64_t* out_id,
    char* out_name,
    size_t name_size)
{
    enum Editor_AllocStatus status;

    assert(state);
    assert(name);
    assert(out_id);
    assert(out_name);
    assert(name_size > 0);

    out_name[0] = '\0';
    *out_id = -1;
    status = choose(state, target, name, out_id, out_name, name_size);
    if( status == EDITOR_ALLOC_OK )
    {
        struct Editor_AllocText current;
        char bytes[4096];
        size_t length;
        int64_t check = -1;

        current.text = state->table_text[0];
        current.length = state->table_length[0];
        length = coined_line(state, &current, target, *out_id, out_name, bytes, sizeof(bytes));
        assert(length > 0);
        record(state, bytes, length);
        /* The id handed out is the one the rule gives the line. */
        assert(Editor_AllocNsLookup(state, out_name, &check, NULL, 0));
        assert(check == *out_id);
        (void)check;
    }
    return status;
}

/* ---- emitting --------------------------------------------------------------------- */

int
Editor_AllocDocKey(
    const char* ns,
    const char* which,
    char* out,
    size_t out_size)
{
    int written;

    assert(ns);
    assert(which);
    assert(out);

    if( strcmp(which, "index") == 0 )
    {
        if( non_config(ns) )
            written = snprintf(out, out_size, "pack:%s.pack", ns);
        else
            written = snprintf(out, out_size, "compack:%s", ns);
    }
    else if( strcmp(which, "names") == 0 )
        written = snprintf(out, out_size, "pack:%s.names", ns);
    else
        return 0;
    return written > 0 && (size_t)written < out_size;
}

static const char* const k_names_header[] = {
    "// Our %s names (docs/PACK_REVCONFIG.md, \"Name tables: one format, one id rule\").",
    "// `id=name` is pinned: a record a client cache holds, whose id that cache fixes.",
    "// `name` alone is server-only: the build numbers it (rscache_nameids.h), so add a",
    "// new one at the end and never write an id for it.",
};

/** Append formatted bytes to out[*at]; 0 when they do not fit. */
static int
put(
    char* out,
    size_t out_size,
    size_t* at,
    const char* format,
    ...)
{
    va_list args;
    int written;

    if( *at >= out_size )
        return 0;
    va_start(args, format);
    written = vsnprintf(out + *at, out_size - *at, format, args);
    va_end(args);
    if( written < 0 || (size_t)written >= out_size - *at )
        return 0;
    *at += (size_t)written;
    return 1;
}

size_t
Editor_AllocNamesAppend(
    const char* ns,
    const struct Editor_AllocText* current,
    int64_t id,
    const char* name,
    char* out,
    size_t out_size)
{
    size_t length;
    size_t at = 0;
    int ok = 1;

    assert(ns);
    assert(current);
    assert(name);
    assert(out);

    length = current->text ? current->length : 0;
    if( length > 0 && current->text[length - 1] != '\n' )
        ok &= put(out, out_size, &at, "\n");
    if( length == 0 )
    {
        for( size_t i = 0; i < sizeof(k_names_header) / sizeof(k_names_header[0]); i++ )
        {
            char line[256];

            snprintf(line, sizeof(line), k_names_header[i], ns);
            ok &= put(out, out_size, &at, "%s\n", line);
        }
    }
    if( id >= 0 )
        ok &= put(out, out_size, &at, "%lld=%s\n", (long long)id, name);
    else
        ok &= put(out, out_size, &at, "%s\n", name);
    return ok ? at : 0;
}

int
Editor_AllocEmitAppend(
    const char* doc_key,
    const struct Editor_AllocText* current,
    const char* bytes,
    size_t length,
    struct Editor_Cmd* out,
    int max)
{
    size_t offset;
    size_t done = 0;
    int count = 0;

    assert(doc_key);
    assert(current);
    assert(bytes || length == 0);
    assert(out || max == 0);

    offset = current->text ? current->length : 0;
    while( done < length )
    {
        size_t chunk = length - done;

        if( chunk > EDITOR_CMD_SPLICE_MAX )
            chunk = EDITOR_CMD_SPLICE_MAX;
        if( count == max )
            return -1;
        Editor_CmdInit(&out[count], EDITOR_DOC_TEXT, doc_key, EDITOR_CMD_TEXT_SPLICE);
        out[count].has_before = 0;
        out[count].has_after = 1;
        out[count].u.text_splice.offset = (uint32_t)(offset + done);
        out[count].u.text_splice.before_len = 0;
        out[count].u.text_splice.after_len = (uint32_t)chunk;
        memcpy(out[count].u.text_splice.text, bytes + done, chunk);
        done += chunk;
        count++;
    }
    return count;
}

enum Editor_AllocStatus
Editor_AllocPlan(
    struct Editor_AllocNs* state,
    const struct Editor_AllocRequest* request,
    struct Editor_Cmd* out,
    int max,
    struct Editor_AllocResult* result)
{
    char key[EDITOR_DOC_KEY_MAX];
    char bytes[4096];
    size_t length;
    int count = 0;
    int written;

    assert(state);
    assert(request);
    assert(request->ns);
    assert(request->name);
    assert(out || max == 0);
    assert(result);
    assert(strcmp(request->ns, state->ns) == 0);
    /* The state numbers the text the commands append to. */
    assert(state->table_count > 0);
    assert(state->table_length[0] == (request->names_file.text ? request->names_file.length : 0));

    memset(result, 0, sizeof(*result));
    result->id = -1;
    result->status = choose(state, request->target, request->name, &result->id, result->name, sizeof(result->name));
    if( result->status != EDITOR_ALLOC_OK )
        return result->status;

    /* The table line: the tree's own table, or the active world's. */
    {
        const struct Editor_AllocText* table = request->world ? &request->world_names_file : &request->names_file;

        if( request->world )
            snprintf(key, sizeof(key), "configs:%s/%s.names", request->world, state->ns);
        else
            Editor_AllocDocKey(state->ns, "names", key, sizeof(key));
        length = coined_line(state, table, request->target, result->id, result->name, bytes, sizeof(bytes));
        assert(length > 0);
        written = Editor_AllocEmitAppend(key, table, bytes, length, out + count, max - count);
    }
    if( written < 0 )
        goto no_room;
    count += written;

    /* The record itself. */
    if( request->add_record )
    {
        if( count == max )
            goto no_room;
        Editor_AllocRecordKey(state->ns, result->name, request->world, key, sizeof(key));
        Editor_CmdInit(&out[count], EDITOR_DOC_CFG, key, EDITOR_CMD_CFG_BLOCK);
        out[count].has_after = 1;
        snprintf(out[count].u.cfg_block.name, sizeof(out[count].u.cfg_block.name), "%s", result->name);
        count++;
    }

    {
        int64_t check = -1;

        if( request->world )
        {
            /* The state numbers the tree's tables: it learns the world's pin
             * as a line of its own copy, so a second coin in this state
             * neither reuses the id nor the name. */
            struct Editor_AllocText current;

            current.text = state->table_text[0];
            current.length = state->table_length[0];
            length = coined_line(state, &current, request->target, result->id, result->name, bytes, sizeof(bytes));
            assert(length > 0);
        }
        record(state, bytes, length);
        assert(Editor_AllocNsLookup(state, result->name, &check, NULL, 0));
        assert(check == result->id);
        (void)check;
    }
    result->command_count = count;
    return EDITOR_ALLOC_OK;

no_room:
    result->status = EDITOR_ALLOC_NO_ROOM;
    result->command_count = 0;
    return EDITOR_ALLOC_NO_ROOM;
}

/* ---- copying a record ---------------------------------------------------------- */

int
Editor_AllocCopyCommandBound(const struct Editor_AllocCopyRequest* request)
{
    int lines = 1;

    assert(request);
    assert(request->source_text || request->source_length == 0);
    for( size_t i = 0; i < request->source_length; i++ )
        lines += request->source_text[i] == '\n';
    /* the table line, at most a few splices of a header-sized append, plus
     * the block add. */
    return lines + 8 + 1;
}

/** "key=value\n" as a TEXT_SPLICE at `offset` of the new record. */
static void
copy_splice_line(
    struct Editor_Cmd* out,
    const char* doc_key,
    size_t offset,
    const char* line,
    size_t length)
{
    Editor_CmdInit(out, EDITOR_DOC_CFG, doc_key, EDITOR_CMD_TEXT_SPLICE);
    out->has_before = 0;
    out->has_after = 1;
    out->u.text_splice.offset = (uint32_t)offset;
    out->u.text_splice.before_len = 0;
    out->u.text_splice.after_len = (uint32_t)(length + 1);
    memcpy(out->u.text_splice.text, line, length);
    out->u.text_splice.text[length] = '\n';
}

/**
 * Every FIELD (and OTHER) line of `source` below its header, as commands on
 * the CFG document `doc_key`, whose block is "[<name>]\n" and nothing else
 * when they apply: a CFG_FIELD insert positioned at its line, or a
 * TEXT_SPLICE of the whole line for one CFG_FIELD cannot carry. `out` has
 * room for one command per line of the source (asserted). Returns the
 * commands written.
 */
static int
copy_block_lines(
    const struct Editor_CfgBlock* source,
    int header,
    const char* doc_key,
    const char* name,
    struct Editor_Cmd* out,
    int max)
{
    int count = 0;
    int line_index = 1;
    /* What CFG_BLOCK add leaves: "[name]\n". */
    size_t record_length = strlen(name) + 3;

    assert(header >= 0);
    (void)max; /* read by the assert below only */
    for( int i = header + 1; i < source->line_count; i++ )
    {
        const struct Editor_CfgLine* line = &source->lines[i];
        const char* text = source->text + line->start;
        char key[EDITOR_CMD_NAME_MAX];
        char spec[EDITOR_CMD_NAME_MAX];
        size_t value_length = line->kind == EDITOR_CFG_LINE_FIELD ? line->length - line->part - 1 : 0;
        int occurrence = 0;
        int spec_ok = 0;

        if( line->kind != EDITOR_CFG_LINE_FIELD && line->kind != EDITOR_CFG_LINE_OTHER )
            continue;
        assert(count < max);
        if( line->kind == EDITOR_CFG_LINE_FIELD && line->part < sizeof(key) )
        {
            memcpy(key, text, line->part);
            key[line->part] = '\0';
            /* The occurrence among the lines copied so far. */
            for( int j = header + 1; j < i; j++ )
                if( source->lines[j].kind == EDITOR_CFG_LINE_FIELD && source->lines[j].part == line->part
                    && memcmp(source->text + source->lines[j].start, key, line->part) == 0 )
                    occurrence++;
            {
                char parsed[EDITOR_CMD_NAME_MAX];
                int parsed_occurrence;
                int parsed_line;

                /* A key the spec grammar cannot name ('#', '@', ...) goes
                 * across as a splice instead. */
                spec_ok = Editor_CfgFieldSpecFormat(key, occurrence, line_index, spec, sizeof(spec))
                          && Editor_CfgFieldSpecParse(
                              spec, parsed, sizeof(parsed), &parsed_occurrence, &parsed_line)
                          && strcmp(parsed, key) == 0;
            }
        }
        if( spec_ok && value_length > 0 && value_length < EDITOR_CMD_VALUE_MAX )
        {
            Editor_CmdInit(&out[count], EDITOR_DOC_CFG, doc_key, EDITOR_CMD_CFG_FIELD);
            out[count].has_before = 0;
            out[count].has_after = 1;
            snprintf(out[count].u.cfg_field.key, sizeof(out[count].u.cfg_field.key), "%s", spec);
            memcpy(out[count].u.cfg_field.after, text + line->part + 1, value_length);
            out[count].u.cfg_field.after[value_length] = '\0';
        }
        else
            copy_splice_line(&out[count], doc_key, record_length, text, line->length);
        count++;
        record_length += line->length + 1;
        line_index++;
    }
    return count;
}

enum Editor_AllocStatus
Editor_AllocCopyPlan(
    struct Editor_AllocNs* state,
    const struct Editor_AllocCopyRequest* request,
    struct Editor_Cmd* out,
    int max,
    struct Editor_AllocResult* result)
{
    struct Editor_AllocRequest alloc;
    struct Editor_CfgBlock source;
    char doc_key[EDITOR_DOC_KEY_MAX];
    enum Editor_AllocStatus status;
    int header;
    int count;

    assert(state);
    assert(request);
    assert(request->ns);
    assert(request->source_name);
    assert(request->new_name);
    assert(request->source_text || request->source_length == 0);
    assert(out || max == 0);
    assert(result);

    memset(result, 0, sizeof(*result));
    result->id = -1;
    Editor_CfgBlockInit(&source);
    Editor_CfgBlockSet(&source, request->source_text ? request->source_text : "", request->source_length);
    header = Editor_CfgBlockHeader(&source);
    if( header < 0 || !Editor_CfgBlockNameIs(&source, request->source_name) )
    {
        Editor_CfgBlockFree(&source);
        result->status = EDITOR_ALLOC_REFUSED;
        return EDITOR_ALLOC_REFUSED;
    }
    /* Room is decided before anything is coined: a plan that cannot be
     * emitted must leave the state as it was. */
    status = EDITOR_ALLOC_OK;
    if( max < Editor_AllocCopyCommandBound(request) )
        status = EDITOR_ALLOC_NO_ROOM;
    for( int i = header + 1; i < source.line_count; i++ )
        if( source.lines[i].length + 1 > EDITOR_CMD_SPLICE_MAX )
            status = EDITOR_ALLOC_NO_ROOM;
    if( status != EDITOR_ALLOC_OK )
    {
        Editor_CfgBlockFree(&source);
        result->status = status;
        return status;
    }

    memset(&alloc, 0, sizeof(alloc));
    alloc.ns = request->ns;
    alloc.name = request->new_name;
    alloc.target = request->target;
    alloc.add_record = 1;
    alloc.names_file = request->names_file;
    alloc.world = request->world;
    alloc.world_names_file = request->world_names_file;
    status = Editor_AllocPlan(state, &alloc, out, max, result);
    if( status != EDITOR_ALLOC_OK )
    {
        Editor_CfgBlockFree(&source);
        return status;
    }
    count = result->command_count;
    Editor_AllocRecordKey(request->ns, result->name, request->world, doc_key, sizeof(doc_key));
    count += copy_block_lines(&source, header, doc_key, result->name, out + count, max - count);
    Editor_CfgBlockFree(&source);
    result->command_count = count;
    return EDITOR_ALLOC_OK;
}

/* ---- the server half of a copy -------------------------------------------------- */

int
Editor_AllocCopyOverlayPath(
    const char* ns,
    const char* new_name,
    const char* root,
    char* out,
    size_t out_size)
{
    char file[EDITOR_DOC_KEY_MAX + sizeof(EDITOR_WORLDFILE_SCRIPTS)];
    const char* key;
    int written;

    assert(ns);
    assert(new_name);
    assert(root);
    assert(root[0]);
    assert(out);
    /* The copy's server half is a new file of the world it is made in (as
     * configs/torirs/thistle.npc's is); the path below server/scripts/ is
     * what the caller keys it by. */
    if( !Editor_WorldFile(root, EDITOR_WORLDFILE_EDITED, new_name, ns, file, sizeof(file)) )
        return 0;
    key = Editor_WorldFileDocKey(file);
    assert(key);
    written = snprintf(out, out_size, "%s", key);
    return written > 0 && (size_t)written < out_size;
}

int
Editor_AllocCopyOverlayBound(
    const struct Editor_AllocOverlayLayer* layers,
    int count)
{
    int lines = 1;

    assert(layers || count == 0);
    for( int l = 0; l < count; l++ )
    {
        assert(layers[l].text || layers[l].length == 0);
        lines++;
        for( size_t i = 0; i < layers[l].length; i++ )
            lines += layers[l].text[i] == '\n';
    }
    /* The CFG_BLOCK add, then at most one command per line of every layer. */
    return lines + 1;
}

int
Editor_AllocCopyOverlayPlan(
    const char* ns,
    const char* source_name,
    const char* new_name,
    const char* world,
    const struct Editor_AllocOverlayLayer* layers,
    int count,
    struct Editor_Cmd* out,
    int max)
{
    struct Editor_CfgRecord* record;
    struct Editor_CfgBlock merged;
    char overlay[EDITOR_DOC_KEY_MAX];
    char doc_key[EDITOR_DOC_KEY_MAX];
    char* text;
    size_t capacity = 16;
    size_t used = 0;
    int stated = 0;
    int emitted = 0;

    assert(ns);
    assert(source_name);
    assert(new_name);
    assert(layers || count == 0);
    assert(out || max == 0);

    if( count == 0 )
        return 0;
    if( !Editor_AllocCopyOverlayPath(ns, new_name, world, overlay, sizeof(overlay))
        || !Editor_CfgOverlayKey(doc_key, ns, new_name, overlay) )
        return -1;
    if( max < Editor_AllocCopyOverlayBound(layers, count) )
        return -1;

    /* The layers resolved the way the pack merges them (rank, then path; the
     * last statement of a field wins, a param by its name): what the record
     * panel shows as the winning rows is what the server reads. */
    record = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*record));
    assert(record);
    Editor_CfgRecordInit(record, ns, source_name);
    for( int l = 0; l < count; l++ )
    {
        assert(layers[l].overlay);
        assert(layers[l].overlay[0]);
        capacity += layers[l].length + 2;
        if( !Editor_CfgRecordAddLayer(record, layers[l].overlay, layers[l].text, layers[l].length) )
        {
            Editor_CfgRecordFree(record);
            ToriMem_Free(ToriMem_Editor(), record);
            return -1;
        }
    }
    Editor_CfgRecordResolve(record, NULL, 0);

    /* One block of the winning statements: "[source]", then key=value. No
     * line is longer than the layer line it came from. */
    capacity += strlen(source_name) + 4;
    text = ToriMem_Alloc(ToriMem_Editor(), capacity);
    assert(text);
    used += (size_t)snprintf(text + used, capacity - used, "[%s]\n", source_name);
    for( int r = 0; r < record->row_count; r++ )
    {
        const struct Editor_CfgRecordRow* row = &record->rows[r];
        int written;

        /* A layer index of 0 is a server overlay here: no cache half was
         * added. */
        if( row->layer < 0 )
            continue;
        if( row->sub[0] )
            written = snprintf(text + used, capacity - used, "%s=%s,%s\n", row->key, row->sub, row->value);
        else
            written = snprintf(text + used, capacity - used, "%s=%s\n", row->key, row->value);
        assert(written > 0);
        assert((size_t)written < capacity - used);
        used += (size_t)written;
        stated++;
    }
    Editor_CfgRecordFree(record);
    ToriMem_Free(ToriMem_Editor(), record);
    if( stated == 0 )
    {
        ToriMem_Free(ToriMem_Editor(), text);
        return 0;
    }

    Editor_CfgBlockInit(&merged);
    Editor_CfgBlockSet(&merged, text, used);
    ToriMem_Free(ToriMem_Editor(), text);
    Editor_CmdInit(&out[emitted], EDITOR_DOC_CFG, doc_key, EDITOR_CMD_CFG_BLOCK);
    out[emitted].has_after = 1;
    snprintf(out[emitted].u.cfg_block.name, sizeof(out[emitted].u.cfg_block.name), "%s", new_name);
    emitted++;
    emitted += copy_block_lines(&merged, Editor_CfgBlockHeader(&merged), doc_key, new_name, out + emitted, max - emitted);
    Editor_CfgBlockFree(&merged);
    return emitted;
}

/* ---- the active world ---------------------------------------------------------- */

static char g_pack_revconfig[256];

void
Editor_AllocSetPackRevconfig(const char* pack_revconfig)
{
    snprintf(g_pack_revconfig, sizeof(g_pack_revconfig), "%s", pack_revconfig ? pack_revconfig : "");
}

const char*
Editor_AllocPackRevconfig(void)
{
    return g_pack_revconfig;
}

const char*
Editor_AllocPackRevconfigLabel(void)
{
    static char label[128];
    const char* base = strrchr(g_pack_revconfig, '/');
    const char* end;

    base = base ? base + 1 : g_pack_revconfig;
    if( strncmp(base, "pack_revconfig_", 15) == 0 )
        base += 15;
    end = strstr(base, ".ini");
    snprintf(label, sizeof(label), "%.*s", (int)(end ? (size_t)(end - base) : strlen(base)), base);
    return label[0] ? label : "this revision";
}

static char g_active_world[EDITOR_WORLD_NAME_LEN_MAX + 1];
static enum Editor_AllocWorldKind g_active_kind = EDITOR_ALLOC_WORLD_TREE;

enum Editor_AllocWorldKind
Editor_AllocSetActiveWorld(const char* content_dir)
{
    char label[64];

    g_active_world[0] = '\0';
    g_active_kind = EDITOR_ALLOC_WORLD_TREE;
    /* null-sentinel: no content tree (a TCP editor server's own) has no world here */
    if( !content_dir || !content_dir[0] )
        return g_active_kind;
    g_active_kind = Editor_AllocWorld(content_dir, g_active_world, sizeof(g_active_world), label, sizeof(label));
    return g_active_kind;
}

void
Editor_AllocAdoptWorld(
    enum Editor_AllocWorldKind kind,
    const char* world)
{
    assert(world);
    assert(strlen(world) <= EDITOR_WORLD_NAME_LEN_MAX);
    /* What the editor server said it serves: nothing here reads the tree. */
    snprintf(g_active_world, sizeof(g_active_world), "%s", world);
    g_active_kind = kind;
}

const char*
Editor_AllocActiveWorld(void)
{
    return g_active_world[0] ? g_active_world : NULL;
}

enum Editor_AllocWorldKind
Editor_AllocActiveWorldKind(void)
{
    return g_active_kind;
}

const char*
Editor_AllocWorldKindName(enum Editor_AllocWorldKind kind)
{
    if( kind == EDITOR_ALLOC_WORLD_OWN )
        return "own";
    if( kind == EDITOR_ALLOC_WORLD_FROZEN )
        return "frozen";
    if( kind == EDITOR_ALLOC_WORLD_UNMADE )
        return "unmade";
    return "tree";
}

void
Editor_AllocRecordKey(
    const char* ns,
    const char* name,
    const char* world,
    char* out,
    size_t out_size)
{
    int written;

    assert(ns);
    assert(name);
    assert(out);
    if( world )
        written = snprintf(out, out_size, "%s:%s@world:%s/%s.%s", ns, name, world, name, ns);
    else
        written = snprintf(out, out_size, "%s:%s", ns, name);
    assert(written > 0 && (size_t)written < out_size);
    (void)written;
}

int
Editor_AllocIsLabelledRevision(const char* name)
{
    assert(name);
    /* tools/pack_revconfig_init.py's rule, LABELLED = ^osrs\d+$: a pack
     * revconfig named for a Jagex revision (osrs1, osrs243), not a world. */
    if( strncmp(name, "osrs", 4) != 0 || !name[4] )
        return 0;
    for( const char* at = name + 4; *at; at++ )
        if( *at < '0' || *at > '9' )
            return 0;
    return 1;
}

int
Editor_AllocWorldNameCheck(
    const char* name,
    char* why,
    size_t why_size)
{
    /* tools/revconfig_new.py DEVICES and RESERVED, in the tool's order. */
    static char const* const k_devices[] = { "con", "prn", "aux", "nul" };
    static char const* const k_reserved[] = { "build", "tables", "edited" };
    size_t length;

    assert(name);
    assert(why);
    assert(why_size > 0);
    why[0] = '\0';
    length = strlen(name);
    if( length == 0 )
    {
        snprintf(why, why_size, "a name is needed");
        return 0;
    }
    if( length < EDITOR_WORLD_NAME_LEN_MIN || length > EDITOR_WORLD_NAME_LEN_MAX )
    {
        snprintf(why, why_size, "%d characters: a name is %d to %d", (int)length, EDITOR_WORLD_NAME_LEN_MIN,
            EDITOR_WORLD_NAME_LEN_MAX);
        return 0;
    }
    if( name[0] < 'a' || name[0] > 'z' )
    {
        snprintf(why, why_size, "'%s' starts with '%c': a name starts with a letter a to z", name, name[0]);
        return 0;
    }
    for( size_t i = 0; i < length; i++ )
    {
        char const c = name[i];
        if( !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') )
        {
            snprintf(why, why_size, "'%s' holds '%c': a name is lowercase a to z, digits and _", name, c);
            return 0;
        }
    }
    if( Editor_AllocIsLabelledRevision(name) )
    {
        snprintf(why, why_size, "'%s' is osrs<number>, the form of a labelled revision (Jagex's cache)", name);
        return 0;
    }
    for( size_t i = 0; i < sizeof(k_devices) / sizeof(k_devices[0]); i++ )
        if( strcmp(name, k_devices[i]) == 0 )
        {
            snprintf(why, why_size, "'%s' is a Windows device name; no folder can take it", name);
            return 0;
        }
    if( length == 4 && (strncmp(name, "com", 3) == 0 || strncmp(name, "lpt", 3) == 0) && name[3] >= '1'
        && name[3] <= '9' )
    {
        snprintf(why, why_size, "'%s' is a Windows device name; no folder can take it", name);
        return 0;
    }
    for( size_t i = 0; i < sizeof(k_reserved) / sizeof(k_reserved[0]); i++ )
        if( strcmp(name, k_reserved[i]) == 0 )
        {
            snprintf(why, why_size, "'%s' already means something in the tree (build, edited, tables)",
                name);
            return 0;
        }
    return 1;
}

enum Editor_AllocWorldKind
Editor_AllocWorld(
    const char* content_dir,
    char* world,
    size_t world_size,
    char* label,
    size_t label_size)
{
    char name[128];
    char path[4400];
    struct stat st;
    int has_folder;

    char why[160];

    assert(content_dir);
    assert(world);
    assert(world_size > EDITOR_WORLD_NAME_LEN_MAX);
    assert(label);
    world[0] = '\0';
    label[0] = '\0';
    if( !g_pack_revconfig[0] )
        return EDITOR_ALLOC_WORLD_TREE;
    /* The world is the pack revconfig's OWN name, ".../pack_revconfig_<name>.ini"
     * -> <name>, as the build's MAPED_WORLD (src/maped/live-editor.mk) and the
     * server's boot world (torirs_server_content.c content_boot_world) read
     * it. Not the first `.revision` folder its [sources] configs lists: that
     * made torirs_extras (configs = configs/osrs243 configs/torirs
     * configs/torirs_extras ...) save into torirs while RUN built and booted
     * torirs_extras, and made osrs1 an editable world. */
    snprintf(name, sizeof(name), "%s", Editor_AllocPackRevconfigLabel());
    snprintf(label, label_size, "%s", name);
    snprintf(path, sizeof(path), "%s/configs/%s/.revision", content_dir, name);
    has_folder = stat(path, &st) == 0;
    /* A name past the most a world's may have is served under no name: cut
     * to fit a buffer it would save into another world's folder. */
    if( strlen(name) > EDITOR_WORLD_NAME_LEN_MAX )
        return EDITOR_ALLOC_WORLD_UNMADE;
    if( Editor_AllocIsLabelledRevision(name) )
    {
        /* Its client half is its cache: frozen whatever the tree holds. A
         * revision with a folder of its own (configs/osrs1) still names it,
         * so its server-only saves, its catalog and RUN's pair are its own;
         * osrs243's layout is the tree's. */
        if( has_folder )
            snprintf(world, world_size, "%s", name);
        return EDITOR_ALLOC_WORLD_FROZEN;
    }
    if( !Editor_AllocWorldNameCheck(name, why, sizeof(why)) )
        return EDITOR_ALLOC_WORLD_UNMADE;
    snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content_dir, name, name);
    if( stat(path, &st) != 0 || !has_folder )
        return EDITOR_ALLOC_WORLD_UNMADE;
    snprintf(world, world_size, "%s", name);
    return EDITOR_ALLOC_WORLD_OWN;
}

enum Editor_AllocWorldKind
Editor_AllocWorldDescribe(
    const char* content_dir,
    char* out,
    size_t out_size)
{
    char world[EDITOR_WORLD_NAME_LEN_MAX + 1];
    char label[128];
    char rev[128];
    char why[160];
    char path[4400];
    struct stat st;
    enum Editor_AllocWorldKind kind;

    assert(content_dir);
    assert(out);
    kind = Editor_AllocWorld(content_dir, world, sizeof(world), label, sizeof(label));
    if( kind == EDITOR_ALLOC_WORLD_TREE )
    {
        if( !RSCache_TreeRev(content_dir, rev, sizeof(rev)) )
            snprintf(rev, sizeof(rev), "<rev>");
        snprintf(out, out_size,
            "serving NO world (no pack revconfig named, e.g. --pack-revconfig pack_revconfig_torirs.ini): saves "
            "go to the tree's own files -- records where pack/%s/<type>.packsources says, names to pack/%s/<ns>.names, "
            "squares to the tree's maps folder, spawns to server/scripts/osrs243/areas/edited/ -- never to a "
            "world's folders",
            rev, rev);
    }
    else if( kind == EDITOR_ALLOC_WORLD_OWN )
        snprintf(out, out_size,
            "serving world %s (OWN, writable): saves go to configs/%s/, maps/%s/ and server/scripts/%s/", world,
            world, world, world);
    else if( kind == EDITOR_ALLOC_WORLD_FROZEN )
    {
        if( world[0] )
            snprintf(out, out_size,
                "serving %s (FROZEN, a labelled revision): saves that change its client (squares, interfaces, "
                "client fields, new records) are refused; server-only saves go to configs/%s/ and "
                "server/scripts/%s/",
                label, world, world);
        else
            snprintf(out, out_size,
                "serving %s (FROZEN, a labelled revision): saves that change its client (squares, interfaces, "
                "client fields, new records) are refused; server-only saves go to the tree's own files",
                label);
    }
    else
    {
        snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content_dir, label, label);
        why[0] = '\0';
        if( !Editor_AllocIsLabelledRevision(label) )
            (void)Editor_AllocWorldNameCheck(label, why, sizeof(why));
        else if( strlen(label) > EDITOR_WORLD_NAME_LEN_MAX )
            snprintf(why, sizeof(why), "%d characters: a name is %d to %d", (int)strlen(label),
                EDITOR_WORLD_NAME_LEN_MIN, EDITOR_WORLD_NAME_LEN_MAX);
        if( why[0] )
            snprintf(out, out_size,
                "world %s cannot be served: %s (a world's name is %d to %d of a-z, 0-9 and _, starting with a "
                "letter: tools/revconfig_new.py check_name); refusing to serve it rather than save its work "
                "under a name cut to fit",
                label, why, EDITOR_WORLD_NAME_LEN_MIN, EDITOR_WORLD_NAME_LEN_MAX);
        else if( stat(path, &st) != 0 )
            snprintf(out, out_size,
                "world %s is not made: %s is missing (tools/pack_revconfig_init.py makes a world's pack "
                "revconfig); refusing to serve it rather than save its work into another world",
                label, path);
        else
            snprintf(out, out_size,
                "world %s is not made: %s/configs/%s/.revision is missing (the marker that gives a world its own "
                "folder); refusing to serve it rather than save its work into another world",
                label, content_dir, label);
    }
    return kind;
}
