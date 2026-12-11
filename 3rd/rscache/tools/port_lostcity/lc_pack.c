#include "lc_pack.h"
#include "tool_posix_compat.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static const char* const pack_types[LC_PACK_COUNT] = {
    "npc", "obj", "seq", "spotanim", "loc", "model", "anim", "animset", "base", "map", "flo", "texture",
};

static char*
sdup(const char* s)
{
    size_t n = strlen(s);
    char* d = malloc(n + 1);
    if( d )
        memcpy(d, s, n + 1);
    return d;
}

/** Replace `*slot` with a copy of `text`, or with NULL when `text` is NULL. */
static int
sset(
    char** slot,
    const char* text)
{
    char* copy = NULL;
    if( text )
    {
        copy = sdup(text);
        if( !copy )
            return 0;
    }
    free(*slot);
    *slot = copy;
    return 1;
}

/* ---- entry storage ------------------------------------------------------ */

/*
 * A pack's entries live in pages of LC_PACK_PAGE_SIZE ids, allocated on the
 * first write to any id in them, in a directory sorted by page number. A lookup
 * is one probe when the pages below are all present (an ordinary dense pack:
 * page k sits at slot k) and a binary search otherwise, which is how an id at
 * 0x01000000 costs one page instead of sixteen million empty slots.
 *
 * 64 ids a page (2.5 KiB) bounds what a lone id costs — a member pack of a
 * handful of ids (969 interface compacks), or ids scattered a page apart —
 * while a dense pack's directory stays a few thousand pointers.
 */
#define LC_PACK_PAGE_BITS 6
#define LC_PACK_PAGE_SIZE (1 << LC_PACK_PAGE_BITS)
#define LC_PACK_PAGE_MASK (LC_PACK_PAGE_SIZE - 1)

struct LC_PackEntry
{
    char* name;
    char* trailing;
    char* preceding;
    char* hashname;
    int hashcode;
    enum LC_PackHashKind hash_kind;
    /** `file("<path>")`: where the id's files are under its kind's folder,
     *  when not at its name. NULL: at the name. */
    char* file;
};

struct LC_PackPage
{
    /** id >> LC_PACK_PAGE_BITS for every id in the page. */
    int key;
    /** Entries in this page carrying a name. */
    int listed;
    struct LC_PackEntry entries[LC_PACK_PAGE_SIZE];
};

/** Directory slot of the first page whose key is >= `key`. */
static int
page_lower_bound(const struct LC_Pack* pack, int key)
{
    if( key < pack->page_count && pack->pages[key]->key == key )
        return key;
    int lo = 0;
    int hi = pack->page_count;
    while( lo < hi )
    {
        int mid = lo + (hi - lo) / 2;
        if( pack->pages[mid]->key < key )
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/** `id`'s entry, or NULL when nothing was ever written to its page. */
static struct LC_PackEntry*
entry_get(const struct LC_Pack* pack, int id)
{
    if( id < 0 )
        return NULL;
    int key = id >> LC_PACK_PAGE_BITS;
    int slot = page_lower_bound(pack, key);
    if( slot >= pack->page_count || pack->pages[slot]->key != key )
        return NULL;
    return &pack->pages[slot]->entries[id & LC_PACK_PAGE_MASK];
}

/** `id`'s entry, its page allocated when absent. */
static struct LC_PackEntry*
entry_make(struct LC_Pack* pack, int id)
{
    assert(id >= 0);
    int key = id >> LC_PACK_PAGE_BITS;
    int slot = page_lower_bound(pack, key);
    if( slot >= pack->page_count || pack->pages[slot]->key != key )
    {
        if( pack->page_count == pack->page_capacity )
        {
            int cap = pack->page_capacity ? pack->page_capacity * 2 : 4;
            struct LC_PackPage** grown = realloc(pack->pages, (size_t)cap * sizeof(*grown));
            assert(grown);
            pack->pages = grown;
            pack->page_capacity = cap;
        }
        struct LC_PackPage* page = calloc(1, sizeof(*page));
        assert(page);
        page->key = key;
        memmove(&pack->pages[slot + 1], &pack->pages[slot],
                (size_t)(pack->page_count - slot) * sizeof(*pack->pages));
        pack->pages[slot] = page;
        pack->page_count++;
    }
    return &pack->pages[slot]->entries[id & LC_PACK_PAGE_MASK];
}

/** The page holding `id`; it must exist. */
static struct LC_PackPage*
page_of(const struct LC_Pack* pack, int id)
{
    int slot = page_lower_bound(pack, id >> LC_PACK_PAGE_BITS);
    assert(slot < pack->page_count);
    return pack->pages[slot];
}

/** Free everything an entry holds and leave it as never written. */
static void
entry_clear(struct LC_PackEntry* entry)
{
    free(entry->name);
    free(entry->trailing);
    free(entry->preceding);
    free(entry->hashname);
    free(entry->file);
    memset(entry, 0, sizeof(*entry));
}

/** Drop `id` entirely — name, comments and hash — keeping the counts right. */
static void
entry_drop(struct LC_Pack* pack, int id)
{
    struct LC_PackEntry* entry = entry_get(pack, id);
    if( !entry )
        return;
    if( entry->name )
    {
        page_of(pack, id)->listed--;
        pack->count--;
    }
    entry_clear(entry);
}

/** The highest listed id at or below `id`, or -1. */
static int
prev_listed(const struct LC_Pack* pack, int id)
{
    if( id < 0 )
        return -1;
    int key = id >> LC_PACK_PAGE_BITS;
    int slot = page_lower_bound(pack, key);
    if( slot >= pack->page_count || pack->pages[slot]->key != key )
    {
        /* Start in the page below, from its top. */
        slot--;
        if( slot < 0 )
            return -1;
        id = (pack->pages[slot]->key << LC_PACK_PAGE_BITS) | LC_PACK_PAGE_MASK;
    }
    for( ; slot >= 0; slot-- )
    {
        const struct LC_PackPage* page = pack->pages[slot];
        int top = page->key == (id >> LC_PACK_PAGE_BITS) ? (id & LC_PACK_PAGE_MASK)
                                                         : LC_PACK_PAGE_MASK;
        if( page->listed == 0 )
            continue;
        for( int i = top; i >= 0; i-- )
        {
            if( page->entries[i].name )
                return (page->key << LC_PACK_PAGE_BITS) | i;
        }
    }
    return -1;
}

int
lc_pack_next(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    if( id == 0x7fffffff )
        return -1;
    id = id < 0 ? 0 : id + 1;
    int key = id >> LC_PACK_PAGE_BITS;
    for( int slot = page_lower_bound(pack, key); slot < pack->page_count; slot++ )
    {
        const struct LC_PackPage* page = pack->pages[slot];
        if( page->listed == 0 )
            continue;
        int from = page->key == key ? (id & LC_PACK_PAGE_MASK) : 0;
        for( int i = from; i < LC_PACK_PAGE_SIZE; i++ )
        {
            if( page->entries[i].name )
                return (page->key << LC_PACK_PAGE_BITS) | i;
        }
    }
    return -1;
}

const char*
lc_pack_name(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    const struct LC_PackEntry* entry = entry_get(pack, id);
    return entry ? entry->name : NULL;
}

const char*
lc_pack_trailing(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    const struct LC_PackEntry* entry = entry_get(pack, id);
    return entry ? entry->trailing : NULL;
}

const char*
lc_pack_preceding(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    const struct LC_PackEntry* entry = entry_get(pack, id);
    return entry ? entry->preceding : NULL;
}

enum LC_PackHashKind
lc_pack_hash_kind(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    const struct LC_PackEntry* entry = entry_get(pack, id);
    return entry ? entry->hash_kind : LC_PACK_HASH_ABSENT;
}

size_t
lc_pack_storage_bytes(const struct LC_Pack* pack)
{
    assert(pack);
    return (size_t)pack->page_count * sizeof(struct LC_PackPage) +
           (size_t)pack->page_capacity * sizeof(struct LC_PackPage*);
}

/* ---- name index ---------------------------------------------------------- */

static uint32_t
index_hash(const char* name)
{
    uint32_t hash = 2166136261u;

    for( ; *name; name++ )
        hash = (hash ^ (uint8_t)*name) * 16777619u;
    return hash;
}

/** The slot holding `name`, or the empty slot where it would go. */
static int
index_slot(const struct LC_Pack* pack, const char* name)
{
    uint32_t mask = (uint32_t)pack->index_capacity - 1;
    uint32_t slot = index_hash(name) & mask;

    for( ;; )
    {
        int32_t id = pack->index_slots[slot];

        if( id < 0 || strcmp(entry_get(pack, id)->name, name) == 0 )
            return (int)slot;
        slot = (slot + 1) & mask;
    }
}

/** Index `id`'s name unless a lower id already carries it: a find answers the
 *  lowest id, as the scan it replaced did. */
static void
index_add(struct LC_Pack* pack, int id)
{
    int slot = index_slot(pack, entry_get(pack, id)->name);

    if( pack->index_slots[slot] < 0 )
    {
        pack->index_slots[slot] = id;
        pack->index_used++;
    }
    else if( pack->index_slots[slot] > id )
    {
        pack->index_slots[slot] = id;
    }
}

static void
index_build(struct LC_Pack* pack)
{
    int needed = 1024;
    int live = pack->count;

    while( needed < live * 2 + 64 )
        needed *= 2;
    if( needed != pack->index_capacity )
    {
        free(pack->index_slots);
        pack->index_slots = (int32_t*)malloc((size_t)needed * sizeof(int32_t));
        assert(pack->index_slots);
        pack->index_capacity = needed;
    }
    memset(pack->index_slots, -1, (size_t)needed * sizeof(int32_t));
    pack->index_used = 0;
    for( int slot = 0; slot < pack->page_count; slot++ )
    {
        const struct LC_PackPage* page = pack->pages[slot];
        for( int i = 0; page->listed && i < LC_PACK_PAGE_SIZE; i++ )
        {
            if( page->entries[i].name )
                index_add(pack, (page->key << LC_PACK_PAGE_BITS) | i);
        }
    }
    pack->index_valid = 1;
}

int
lc_pack_set(struct LC_Pack* pack, int id, const char* name)
{
    assert(pack && name);
    if( id < 0 || id > LC_PACK_ID_MAX )
        return 0;
    struct LC_PackEntry* entry = entry_make(pack, id);
    int was_listed = entry->name != NULL;
    /* A rename takes the old name out of the index, which open addressing
     * cannot do in place: rebuild on the next find instead. A first name for an
     * empty id, which is what an allocation is, goes straight in. */
    if( pack->index_valid )
    {
        if( was_listed || (pack->index_used + 1) * 2 > pack->index_capacity )
            pack->index_valid = 0;
    }
    /* Comments are deliberately untouched: a rename does not retract what
     * someone wrote about the id. */
    if( !sset(&entry->name, name) )
        return 0;
    if( !was_listed )
    {
        page_of(pack, id)->listed++;
        pack->count++;
    }
    if( pack->index_valid )
        index_add(pack, id);
    if( id + 1 > pack->max )
        pack->max = id + 1;
    return 1;
}

/* ---- tombstones ---------------------------------------------------------- */

static int
tombstone_add(struct LC_Pack* pack, int id)
{
    if( pack->tombstone_count == pack->tombstone_capacity )
    {
        int cap = pack->tombstone_capacity ? pack->tombstone_capacity * 2 : 16;
        int* grown = realloc(pack->tombstones, (size_t)cap * sizeof(int));
        if( !grown )
            return 0;
        pack->tombstones = grown;
        pack->tombstone_capacity = cap;
    }
    pack->tombstones[pack->tombstone_count++] = id;
    return 1;
}

int
lc_pack_remove(struct LC_Pack* pack, int id)
{
    assert(pack);
    if( !lc_pack_name(pack, id) )
        return 0;
    pack->index_valid = 0;
    entry_drop(pack, id);
    /* The engine recomputes max from the file it reads, so dropping the top id
     * has to lower it here too — otherwise the next allocation lands past the
     * end of what gets written and leaves an id no line accounts for. */
    if( id + 1 == pack->max )
        pack->max = prev_listed(pack, id) + 1;
    /* Say it out loud. A save merges against the file it is replacing, so an id
     * that is merely absent comes straight back; only a recorded removal is a
     * removal. */
    tombstone_add(pack, id);
    pack->removed++;
    return 1;
}

/* ---- growable text ------------------------------------------------------- */

struct LC_Text
{
    char* data;
    size_t len;
    size_t cap;
};

static int
text_append(
    struct LC_Text* text,
    const char* bytes,
    size_t len)
{
    if( text->len + len + 1 > text->cap )
    {
        size_t cap = text->cap ? text->cap : 4096;
        while( cap < text->len + len + 1 )
            cap *= 2;
        char* grown = realloc(text->data, cap);
        if( !grown )
            return 0;
        text->data = grown;
        text->cap = cap;
    }
    memcpy(text->data + text->len, bytes, len);
    text->len += len;
    text->data[text->len] = '\0';
    return 1;
}

static int
text_str(
    struct LC_Text* text,
    const char* str)
{
    return text_append(text, str, strlen(str));
}

static void
text_free(struct LC_Text* text)
{
    free(text->data);
    text->data = NULL;
    text->len = text->cap = 0;
}

/* ---- hash fields -------------------------------------------------------- */

static char*
find_unquoted(
    char* s,
    const char* needle)
{
    int in_quote = 0;
    int escaped = 0;
    size_t nlen = strlen(needle);
    for( char* p = s; *p; p++ )
    {
        if( escaped )
        {
            escaped = 0;
            continue;
        }
        if( in_quote && *p == '\\' )
        {
            escaped = 1;
            continue;
        }
        if( *p == '"' )
        {
            in_quote = !in_quote;
            continue;
        }
        if( !in_quote && strncmp(p, needle, nlen) == 0 )
            return p;
    }
    return NULL;
}

/** Decode a `hashname("…")` payload. `\"` and `\\` are the only escapes. */
static char*
unquote_hashname(const char* quoted, size_t quoted_len)
{
    char* out = malloc(quoted_len + 1);
    if( !out )
        return NULL;
    size_t w = 0;
    int escaped = 0;
    for( size_t i = 0; i < quoted_len; i++ )
    {
        if( escaped )
        {
            out[w++] = quoted[i];
            escaped = 0;
            continue;
        }
        if( quoted[i] == '\\' )
        {
            escaped = 1;
            continue;
        }
        out[w++] = quoted[i];
    }
    out[w] = '\0';
    return out;
}

static int
append_quoted_hashname(
    struct LC_Text* out,
    const char* name)
{
    if( !text_str(out, " hashname(\"") )
        return 0;
    for( const char* p = name; *p; p++ )
    {
        if( *p == '"' || *p == '\\' )
        {
            if( !text_append(out, "\\", 1) )
                return 0;
        }
        if( !text_append(out, p, 1) )
            return 0;
    }
    return text_str(out, "\")");
}

/**
 * Peel a trailing `file("<path>")` off `name`: where the group's files are,
 * under its kind's folder, when that is not `<name>` itself. It is the last
 * field on a line, after any hash field. The path is relative and plain: no
 * quote, backslash, leading `/` or `..` component.
 *
 * Returns 0 when the field is malformed; *out_file is NULL when there is none.
 */
static int
peel_file_field(
    char* name,
    char** out_file)
{
    *out_file = NULL;
    char* tok = find_unquoted(name, "file(\"");
    if( !tok )
        return 1;
    if( tok == name || (tok[-1] != ' ' && tok[-1] != '\t') )
        return 0;
    char* path = tok + 6;
    char* end_quote = strchr(path, '"');
    if( !end_quote || end_quote[1] != ')' || end_quote == path )
        return 0;
    char* rest = end_quote + 2;
    while( *rest == ' ' || *rest == '\t' )
        rest++;
    if( *rest )
        return 0;
    for( char* p = path; p < end_quote; p++ )
    {
        if( *p == '\\' )
            return 0;
        if( (p == path || p[-1] == '/') && p[0] == '.' && p[1] == '.' &&
            (p + 2 == end_quote || p[2] == '/') )
            return 0;
    }
    if( path[0] == '/' )
        return 0;
    *out_file = malloc((size_t)(end_quote - path) + 1);
    assert(*out_file);
    memcpy(*out_file, path, (size_t)(end_quote - path));
    (*out_file)[end_quote - path] = '\0';
    char* cut = tok;
    while( cut > name && (cut[-1] == ' ' || cut[-1] == '\t') )
        cut--;
    *cut = '\0';
    return 1;
}

/**
 * Peel a trailing `hashname("…")` or `hashcode(N)` off `name`.
 *
 * Returns 0 when the trailing field is malformed (both forms, leftover tokens,
 * a broken quote). `name` is then left as the pack name only.
 */
static int
peel_hash_field(
    char* name,
    char** out_hashname,
    int* out_code,
    enum LC_PackHashKind* out_kind)
{
    *out_hashname = NULL;
    *out_code = 0;
    *out_kind = LC_PACK_HASH_ABSENT;

    char* name_tok = find_unquoted(name, "hashname(");
    char* code_tok = find_unquoted(name, "hashcode(");
    if( !name_tok && !code_tok )
        return 1;
    if( name_tok && code_tok )
        return 0;

    char* tok = name_tok ? name_tok : code_tok;
    if( tok != name )
    {
        if( tok[-1] != ' ' && tok[-1] != '\t' )
            return 0;
        char* cut = tok;
        while( cut > name && (cut[-1] == ' ' || cut[-1] == '\t') )
            cut--;
        *cut = '\0';
    }
    else
        return 0;

    if( name_tok )
    {
        if( strncmp(tok, "hashname(\"", 10) != 0 )
            return 0;
        char* p = tok + 10;
        int escaped = 0;
        char* end_quote = NULL;
        for( ; *p; p++ )
        {
            if( escaped )
            {
                escaped = 0;
                continue;
            }
            if( *p == '\\' )
            {
                escaped = 1;
                continue;
            }
            if( *p == '"' )
            {
                end_quote = p;
                break;
            }
        }
        if( !end_quote || end_quote[1] != ')' )
            return 0;
        char* rest = end_quote + 2;
        while( *rest == ' ' || *rest == '\t' )
            rest++;
        if( *rest )
            return 0;
        *out_hashname = unquote_hashname(tok + 10, (size_t)(end_quote - (tok + 10)));
        if( !*out_hashname )
            return 0;
        *out_kind = LC_PACK_HASH_NAME;
        return 1;
    }

    if( strncmp(tok, "hashcode(", 9) != 0 )
        return 0;
    char* num = tok + 9;
    char* end = NULL;
    long code = strtol(num, &end, 0);
    if( !end || end == num || *end != ')' )
        return 0;
    end++;
    while( *end == ' ' || *end == '\t' )
        end++;
    if( *end )
        return 0;
    if( code < (long)(-2147483647 - 1) || code > 2147483647L )
        return 0;
    *out_code = (int)code;
    *out_kind = LC_PACK_HASH_CODE;
    return 1;
}

/* ---- load ---------------------------------------------------------------- */

/**
 * Is this line a comment or blank — i.e. content to carry, not a record?
 *
 * The engine's loader requires a record line to start with digits (`/^\d+=/`);
 * everything else it skips. Here the same test decides whether the line is
 * *kept* as prose or *counted* as malformed, which is the whole difference
 * between a file that survives a rewrite and one that gets thinned.
 */
static int
line_is_prose(const char* line)
{
    const char* scan = line;
    while( *scan == ' ' || *scan == '\t' || *scan == '\r' || *scan == '\n' )
        scan++;
    if( !*scan )
        return 1; /* blank */
    return scan[0] == '/' && scan[1] == '/';
}

int
lc_pack_load(
    struct LC_Pack* pack,
    const char* path,
    const char* type,
    int allow_missing)
{
    assert(pack && path && type);
    memset(pack, 0, sizeof(*pack));
    snprintf(pack->type, sizeof(pack->type), "%s", type);

    FILE* f = fopen(path, "rb");
    if( !f )
    {
        if( allow_missing )
            return 1;
        fprintf(stderr, "pack: cannot open %s\n", path);
        return 0;
    }

    /*
     * Prose accumulates here until an id line claims it. Before the first id
     * that is the file header (`preamble`); after the last it is the `trailer`.
     *
     * A line longer than the buffer arrives in two reads, and because both are
     * appended raw it reassembles byte for byte — so an over-long comment costs
     * nothing. An over-long `id=name` line would not survive, which is why the
     * buffer is wide enough that no pack file in any tree comes close.
     */
    struct LC_Text pending = { 0 };
    int have_id = 0;
    int ok = 1;

    char line[2048];
    while( ok && fgets(line, sizeof(line), f) )
    {
        if( line_is_prose(line) )
        {
            ok = text_append(&pending, line, strlen(line));
            continue;
        }

        /* Split off a trailing `//` comment before the name is measured. Layer-1
         * packs used one to carry the cache name an alias stands in for
         * (`3254=guard  // cache: guard1`), and that convention is now the only
         * way to record the provenance the directory split used to encode. */
        char* note = find_unquoted(line, "//");
        char* raw_note = NULL;
        if( note )
        {
            /* Take the whitespace before `//` with it, so a save reproduces the
             * padding rather than re-deciding it. */
            char* pad = note;
            while( pad > line && (pad[-1] == ' ' || pad[-1] == '\t') )
                pad--;
            size_t note_len = strlen(note);
            while( note_len > 0 && (note[note_len - 1] == '\n' || note[note_len - 1] == '\r') )
                note_len--;
            raw_note = malloc((size_t)(note - pad) + note_len + 1);
            if( !raw_note )
            {
                ok = 0;
                break;
            }
            memcpy(raw_note, pad, (size_t)(note - pad));
            memcpy(raw_note + (note - pad), note, note_len);
            raw_note[(size_t)(note - pad) + note_len] = '\0';
            *pad = '\0';
        }

        char* eq = strchr(line, '=');
        if( !eq )
        {
            free(raw_note);
            pack->malformed++;
            continue;
        }
        *eq = '\0';
        char* name = eq + 1;

        while( *name == ' ' || *name == '\t' )
            name++;
        size_t n = strlen(name);
        while( n > 0 && (name[n - 1] == '\n' || name[n - 1] == '\r' || name[n - 1] == ' ' ||
                         name[n - 1] == '\t') )
            name[--n] = '\0';

        char* end = NULL;
        char* key = line;
        while( *key == ' ' || *key == '\t' )
            key++;
        long id = strtol(key, &end, 10);
        size_t key_len = end ? (size_t)(end - key) : 0;
        while( end && (*end == ' ' || *end == '\t') )
            end++;
        if( n == 0 || key_len == 0 || !end || *end != '\0' || id < 0 || id > LC_PACK_ID_MAX )
        {
            free(raw_note);
            pack->malformed++;
            continue;
        }

        char* hashname = NULL;
        char* file = NULL;
        int hashcode = 0;
        enum LC_PackHashKind hash_kind = LC_PACK_HASH_ABSENT;
        if( !peel_file_field(name, &file) ||
            !peel_hash_field(name, &hashname, &hashcode, &hash_kind) )
        {
            free(file);
            free(hashname);
            free(raw_note);
            pack->malformed++;
            continue;
        }
        n = strlen(name);
        if( n == 0 )
        {
            free(file);
            free(hashname);
            free(raw_note);
            pack->malformed++;
            continue;
        }

        if( !lc_pack_set(pack, (int)id, name) )
        {
            free(file);
            free(hashname);
            free(raw_note);
            ok = 0;
            break;
        }
        if( hash_kind == LC_PACK_HASH_NAME )
        {
            if( !lc_pack_set_hashname(pack, (int)id, hashname) )
            {
                free(hashname);
                free(raw_note);
                ok = 0;
                break;
            }
        }
        else if( hash_kind == LC_PACK_HASH_CODE )
        {
            if( !lc_pack_set_hashcode(pack, (int)id, hashcode) )
            {
                free(hashname);
                free(raw_note);
                ok = 0;
                break;
            }
        }
        free(hashname);
        struct LC_PackEntry* entry = entry_get(pack, (int)id);
        free(entry->file);
        entry->file = file;
        free(entry->trailing);
        entry->trailing = raw_note;

        if( pending.len > 0 )
        {
            if( !have_id )
                pack->preamble = pending.data; /* the file header */
            else
            {
                free(entry->preceding);
                entry->preceding = pending.data;
            }
            memset(&pending, 0, sizeof(pending));
        }
        have_id = 1;
    }

    /* Whatever is left anchors to no id at all. */
    if( ok && pending.len > 0 )
    {
        if( have_id )
            pack->trailer = pending.data;
        else
            pack->preamble = pending.data;
        memset(&pending, 0, sizeof(pending));
    }
    text_free(&pending);
    fclose(f);

    if( !ok )
        return 0;
    if( pack->malformed )
        fprintf(stderr, "pack: %s has %d %s neither a comment nor `id=name`\n", path,
                pack->malformed, pack->malformed == 1 ? "line that is" : "lines that are");
    return 1;
}

/* ---- notes -------------------------------------------------------------- */

const char*
lc_pack_note(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    const char* trailing = lc_pack_trailing(pack, id);
    if( !trailing )
        return NULL;
    const char* scan = strstr(trailing, "//");
    if( !scan )
        return NULL;
    scan += 2;
    while( *scan == ' ' || *scan == '\t' )
        scan++;
    return scan;
}

int
lc_pack_set_note(
    struct LC_Pack* pack,
    int id,
    const char* text)
{
    assert(pack);
    if( id < 0 )
        return 0;
    /* null-sentinel: NULL clears the note */
    if( !text )
    {
        struct LC_PackEntry* entry = entry_get(pack, id);
        return entry ? sset(&entry->trailing, NULL) : 1;
    }
    char* raw = malloc(strlen(text) + 6);
    if( !raw )
        return 0;
    /* Two spaces then `//`, matching what the existing files use. */
    sprintf(raw, "  // %s", text);
    struct LC_PackEntry* entry = entry_make(pack, id);
    free(entry->trailing);
    entry->trailing = raw;
    return 1;
}

static void
hash_clear_entry(struct LC_PackEntry* entry)
{
    free(entry->hashname);
    entry->hashname = NULL;
    entry->hashcode = 0;
    entry->hash_kind = LC_PACK_HASH_ABSENT;
}

const char*
lc_pack_file(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    const struct LC_PackEntry* entry = entry_get(pack, id);
    return entry ? entry->file : NULL;
}

int
lc_pack_set_file(
    struct LC_Pack* pack,
    int id,
    const char* path)
{
    assert(pack);
    assert(id >= 0);
    struct LC_PackEntry* entry = entry_get(pack, id);
    assert(entry);
    assert(entry->name);
    return sset(&entry->file, path);
}

const char*
lc_pack_hashname(
    const struct LC_Pack* pack,
    int id)
{
    assert(pack);
    const struct LC_PackEntry* entry = entry_get(pack, id);
    if( !entry || entry->hash_kind != LC_PACK_HASH_NAME )
        return NULL;
    return entry->hashname;
}

int
lc_pack_hashcode(
    const struct LC_Pack* pack,
    int id,
    int* out)
{
    assert(pack && out);
    const struct LC_PackEntry* entry = entry_get(pack, id);
    if( !entry || entry->hash_kind != LC_PACK_HASH_CODE )
        return 0;
    *out = entry->hashcode;
    return 1;
}

int
lc_pack_set_hashname(
    struct LC_Pack* pack,
    int id,
    const char* name)
{
    assert(pack && name);
    if( id < 0 )
        return 0;
    struct LC_PackEntry* entry = entry_make(pack, id);
    hash_clear_entry(entry);
    if( !sset(&entry->hashname, name) )
        return 0;
    entry->hash_kind = LC_PACK_HASH_NAME;
    return 1;
}

int
lc_pack_set_hashcode(
    struct LC_Pack* pack,
    int id,
    int code)
{
    assert(pack);
    if( id < 0 )
        return 0;
    struct LC_PackEntry* entry = entry_make(pack, id);
    hash_clear_entry(entry);
    entry->hashcode = code;
    entry->hash_kind = LC_PACK_HASH_CODE;
    return 1;
}

int
lc_pack_clear_hash(
    struct LC_Pack* pack,
    int id)
{
    assert(pack);
    if( id < 0 )
        return 0;
    struct LC_PackEntry* entry = entry_make(pack, id);
    hash_clear_entry(entry);
    entry->hash_kind = LC_PACK_HASH_NONE;
    return 1;
}

/* ---- save --------------------------------------------------------------- */

int
lc_pack_synthetic_id(
    const char* type,
    const char* name)
{
    assert(type && name);
    size_t type_len = strlen(type);

    if( strncmp(name, type, type_len) != 0 || name[type_len] != '_' )
        return -1;

    const char* digits = name + type_len + 1;
    if( !*digits )
        return -1;
    /* Leading zeros would make two spellings of one id, and nothing writes
     * them, so `param_007` is not param 7 — it is a name that happens to look
     * like one, and treating it as an id would bind it silently. */
    if( digits[0] == '0' && digits[1] )
        return -1;
    for( const char* c = digits; *c; c++ )
    {
        if( *c < '0' || *c > '9' )
            return -1;
    }

    long id = strtol(digits, NULL, 10);
    if( id < 0 || id > 0x7fffffff )
        return -1;
    return (int)id;
}

/** Does the id carry prose or a hash field? Filler lines are kept for this. */
static int
has_comment(const struct LC_PackEntry* entry)
{
    if( entry->trailing )
        return 1;
    if( entry->preceding )
        return 1;
    if( entry->hash_kind == LC_PACK_HASH_NAME || entry->hash_kind == LC_PACK_HASH_CODE )
        return 1;
    return 0;
}

/** Would `sparse` omit this line? */
static int
is_omitted_filler(const struct LC_Pack* pack, const struct LC_PackEntry* entry, int id)
{
    if( lc_pack_synthetic_id(pack->type, entry->name) != id )
        return 0;
    return !has_comment(entry);
}

int
lc_pack_named_count(const struct LC_Pack* pack)
{
    int real = 0;
    assert(pack);
    LC_PACK_FOR_EACH(pack, id)
    {
        if( lc_pack_synthetic_id(pack->type, lc_pack_name(pack, id)) != id )
            real++;
    }
    return real;
}

static int
pack_render(
    const struct LC_Pack* pack,
    int sparse,
    struct LC_Text* out,
    int* out_lines)
{
    int lines = 0;

    if( pack->preamble && !text_str(out, pack->preamble) )
        return 0;
    LC_PACK_FOR_EACH(pack, id)
    {
        const struct LC_PackEntry* entry = entry_get(pack, id);
        if( sparse && is_omitted_filler(pack, entry, id) )
            continue;
        if( entry->preceding && !text_str(out, entry->preceding) )
            return 0;

        char head[64];
        snprintf(head, sizeof(head), "%d=", id);
        if( !text_str(out, head) || !text_str(out, entry->name) )
            return 0;
        if( entry->hash_kind == LC_PACK_HASH_NAME && entry->hashname )
        {
            if( !append_quoted_hashname(out, entry->hashname) )
                return 0;
        }
        else if( entry->hash_kind == LC_PACK_HASH_CODE )
        {
            char code[32];
            snprintf(code, sizeof(code), " hashcode(%d)", entry->hashcode);
            if( !text_str(out, code) )
                return 0;
        }
        if( entry->file && (!text_str(out, " file(\"") || !text_str(out, entry->file) ||
                            !text_str(out, "\")")) )
            return 0;
        if( entry->trailing && !text_str(out, entry->trailing) )
            return 0;
        if( !text_str(out, "\n") )
            return 0;
        lines++;
    }
    if( pack->trailer && !text_str(out, pack->trailer) )
        return 0;

    *out_lines = lines;
    return 1;
}

/**
 * The pack as it will be written: the file at `path` with `pack` laid over it.
 *
 * Starting from disk rather than from memory is what makes a save a merge. A tool
 * that regenerates one namespace holds only the ids it generated; anything else
 * in the file is someone else's, and the only way not to delete it is to read it
 * back before writing.
 */
static int
pack_merged_snapshot(
    const struct LC_Pack* pack,
    const char* path,
    struct LC_Pack* out)
{
    if( !lc_pack_load(out, path, pack->type, 1) )
        return 0;
    out->added = pack->added;
    out->removed = pack->removed;
    /* A malformed line in the file being replaced is not this write's news. */
    out->malformed = 0;

    for( int i = 0; i < pack->tombstone_count; i++ )
    {
        int id = pack->tombstones[i];
        if( lc_pack_name(out, id) )
            entry_drop(out, id);
    }

    LC_PACK_FOR_EACH(pack, id)
    {
        const struct LC_PackEntry* from = entry_get(pack, id);
        if( !lc_pack_set(out, id, from->name) )
            return 0;
        struct LC_PackEntry* to = entry_get(out, id);
        /* Comments the caller carries win; comments only the file has survive.
         * The usual case is that the caller loaded this same file, so the two
         * agree and neither rule is doing anything. */
        if( from->trailing && !sset(&to->trailing, from->trailing) )
            return 0;
        if( from->preceding && !sset(&to->preceding, from->preceding) )
            return 0;
        if( from->file && !sset(&to->file, from->file) )
            return 0;
        if( from->hash_kind != LC_PACK_HASH_ABSENT )
        {
            hash_clear_entry(to);
            to->hash_kind = from->hash_kind;
            if( from->hash_kind == LC_PACK_HASH_NAME )
            {
                if( !sset(&to->hashname, from->hashname) )
                    return 0;
            }
            else if( from->hash_kind == LC_PACK_HASH_CODE )
                to->hashcode = from->hashcode;
        }
    }
    if( pack->preamble && !sset(&out->preamble, pack->preamble) )
        return 0;
    if( pack->trailer && !sset(&out->trailer, pack->trailer) )
        return 0;

    out->index_valid = 0;
    out->max = prev_listed(out, 0x7fffffff) + 1;
    return 1;
}

/** The file's bytes, or NULL. `*out_len` is set on success. */
static char*
slurp(
    const char* path,
    size_t* out_len)
{
    FILE* f = fopen(path, "rb");
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(f);
        return NULL;
    }
    char* data = malloc((size_t)size + 1);
    if( !data )
    {
        fclose(f);
        return NULL;
    }
    if( size > 0 && fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        free(data);
        fclose(f);
        return NULL;
    }
    data[size] = '\0';
    *out_len = (size_t)size;
    fclose(f);
    return data;
}

/** The path a report should name: the last two components, or the whole thing. */
static const char*
path_tail(const char* path)
{
    const char* last = NULL;
    for( const char* scan = path; *scan; scan++ )
    {
        if( *scan == '/' || *scan == '\\' )
            last = scan;
    }
    if( !last )
        return path;
    for( const char* scan = last - 1; scan >= path; scan-- )
    {
        if( *scan == '/' || *scan == '\\' )
            return scan + 1;
    }
    return path;
}

static int
pack_write(
    const struct LC_Pack* pack,
    const char* path,
    int sparse,
    int quiet)
{
    assert(pack && path);

    struct LC_Pack merged;
    if( !pack_merged_snapshot(pack, path, &merged) )
    {
        lc_pack_free(&merged);
        return 0;
    }

    struct LC_Text text = { 0 };
    int lines = 0;
    if( !pack_render(&merged, sparse, &text, &lines) )
    {
        text_free(&text);
        lc_pack_free(&merged);
        return 0;
    }
    int named = lc_pack_named_count(&merged);
    lc_pack_free(&merged);

    if( text.len == 0 )
    {
        /* Not an empty namespace — a namespace the cache does not name. Leaving
         * a file of pure filler behind would say the opposite. A file holding
         * only prose does not reach here: the prose is bytes. */
        text_free(&text);
        remove(path);
        return 1;
    }

    /* Unchanged means unchanged: no write, no mtime bump, and nothing printed.
     * That is what makes the report below worth reading — a line only appears
     * when a pack actually moved. */
    size_t existing_len = 0;
    char* existing = slurp(path, &existing_len);
    if( existing && existing_len == text.len && memcmp(existing, text.data, text.len) == 0 )
    {
        free(existing);
        text_free(&text);
        return 1;
    }
    free(existing);

    FILE* f = fopen(path, "wb");
    if( !f )
    {
        fprintf(stderr, "pack: cannot write %s\n", path);
        text_free(&text);
        return 0;
    }
    size_t wrote = fwrite(text.data, 1, text.len, f);
    int ok = wrote == text.len;
    if( fclose(f) != 0 )
        ok = 0;
    text_free(&text);
    if( !ok )
    {
        fprintf(stderr, "pack: short write to %s\n", path);
        return 0;
    }

    /*
     * A removal reported here with no `lc_pack_remove` behind it is impossible by
     * construction, which is the point of printing it: the counter is only
     * touched by the explicit path, so a non-zero `-N` is always something
     * someone asked for.
     */
    if( quiet )
        return 1;

    char delta[64] = "";
    if( pack->added && pack->removed )
        snprintf(delta, sizeof(delta), " (+%d, -%d)", pack->added, pack->removed);
    else if( pack->added )
        snprintf(delta, sizeof(delta), " (+%d)", pack->added);
    else if( pack->removed )
        snprintf(delta, sizeof(delta), " (-%d)", pack->removed);
    printf("  %-28s %6d %s, %d named%s\n", path_tail(path), lines,
           lines == 1 ? "line " : "lines", named, delta);
    return 1;
}

int
lc_pack_save(
    const struct LC_Pack* pack,
    const char* path)
{
    return pack_write(pack, path, 0, 0);
}

int
lc_pack_save_quiet(
    const struct LC_Pack* pack,
    const char* path)
{
    return pack_write(pack, path, 0, 1);
}

int
lc_pack_save_sparse(
    const struct LC_Pack* pack,
    const char* path)
{
    return pack_write(pack, path, 1, 0);
}

void
lc_pack_free(struct LC_Pack* pack)
{
    if( !pack )
        return;
    for( int slot = 0; slot < pack->page_count; slot++ )
    {
        struct LC_PackPage* page = pack->pages[slot];
        for( int i = 0; i < LC_PACK_PAGE_SIZE; i++ )
            entry_clear(&page->entries[i]);
        free(page);
    }
    free(pack->pages);
    free(pack->preamble);
    free(pack->trailer);
    free(pack->tombstones);
    free(pack->index_slots);
    memset(pack, 0, sizeof(*pack));
}

int
lc_pack_find(
    const struct LC_Pack* pack,
    const char* name)
{
    /* The index is a cache over `names`, so building it is not a change to the
     * pack a caller can observe; hence the cast. */
    struct LC_Pack* indexed = (struct LC_Pack*)pack;

    assert(pack && name);
    if( !pack->index_valid )
        index_build(indexed);
    return pack->index_slots[index_slot(pack, name)];
}

int
lc_pack_alloc(
    struct LC_Pack* pack,
    const char* name)
{
    return lc_pack_alloc_from(pack, name, 0);
}

int
lc_pack_alloc_from(
    struct LC_Pack* pack,
    const char* name,
    int base)
{
    assert(pack && name);
    int existing = lc_pack_find(pack, name);
    if( existing >= 0 )
        return existing;
    int id = pack->max > base ? pack->max : base;
    if( !lc_pack_set(pack, id, name) )
        return -1;
    pack->added++;
    return id;
}

int
lc_packs_load(
    struct LC_Packs* packs,
    const char* content_dir)
{
    assert(packs && content_dir);
    memset(packs, 0, sizeof(*packs));
    for( int i = 0; i < LC_PACK_COUNT; i++ )
    {
        char path[1024];
        snprintf(path, sizeof(path), "%s/pack/%s.pack", content_dir, pack_types[i]);
        if( !lc_pack_load(&packs->packs[i], path, pack_types[i], 0) )
            return 0;
    }
    return 1;
}

void
lc_packs_free(struct LC_Packs* packs)
{
    if( !packs )
        return;
    for( int i = 0; i < LC_PACK_COUNT; i++ )
        lc_pack_free(&packs->packs[i]);
    memset(packs, 0, sizeof(*packs));
}

int
lc_packs_write(
    const struct LC_Packs* packs,
    const char* content_dir)
{
    assert(packs && content_dir);
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s/pack", content_dir);
    tool_mkdir(dir);

    for( int i = 0; i < LC_PACK_COUNT; i++ )
    {
        const struct LC_Pack* pack = &packs->packs[i];
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s.pack", dir, pack->type);
        if( !lc_pack_save(pack, path) )
            return 0;
    }
    return 1;
}
