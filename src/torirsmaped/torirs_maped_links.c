/*
 * Editor links: what a world compiles, and the triggers, config entries,
 * spawn rows and new-trigger targets found through it. torirs_maped_links.h
 * has the contract.
 */

#include "torirsmaped/torirs_maped_links.h"

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- small helpers -------------------------------------------------------------- */

static char*
links_strdup(const char* text)
{
    size_t const length = strlen(text);
    char* copy = malloc(length + 1);
    assert(copy);
    memcpy(copy, text, length + 1);
    return copy;
}

static int
links_ends_with(
    const char* text,
    const char* suffix)
{
    size_t const n = strlen(text);
    size_t const m = strlen(suffix);
    return n >= m && strcmp(text + n - m, suffix) == 0;
}

static int
links_starts_with(
    const char* text,
    const char* prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

/** `rel` lies under folder `root` (both content-relative, `root` with or
 *  without its trailing '/'). */
static int
links_under(
    const char* rel,
    const char* root)
{
    size_t n = strlen(root);
    while( n > 0 && root[n - 1] == '/' )
        n--;
    return n > 0 && strncmp(rel, root, n) == 0 && rel[n] == '/';
}

static int
links_is_dir(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static int
links_is_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

/** The whole of `content_dir`/`rel`, terminated (caller frees); NULL when
 *  it cannot be read. */
static char*
links_read(
    const char* content_dir,
    const char* rel,
    size_t* out_length)
{
    char path[1400];
    FILE* file;
    long size;
    char* text;
    size_t got;

    snprintf(path, sizeof(path), "%s/%s", content_dir, rel);
    file = fopen(path, "rb");
    if( !file )
        return NULL;
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(file);
        return NULL;
    }
    text = malloc((size_t)size + 1);
    assert(text);
    got = fread(text, 1, (size_t)size, file);
    text[got] = '\0';
    fclose(file);
    if( out_length )
        *out_length = got;
    return text;
}

struct LinksList
{
    char** items;
    int count;
    int capacity;
};

static void
links_list_add(
    struct LinksList* list,
    const char* text)
{
    if( list->count == list->capacity )
    {
        int const capacity = list->capacity ? list->capacity * 2 : 256;
        char** grown = realloc(list->items, (size_t)capacity * sizeof(*grown));
        assert(grown);
        list->items = grown;
        list->capacity = capacity;
    }
    list->items[list->count++] = links_strdup(text);
}

static int
links_cmp(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

/** Sort and drop repeats. */
static void
links_list_sort(struct LinksList* list)
{
    int kept = 0;

    if( list->count == 0 )
        return;
    qsort(list->items, (size_t)list->count, sizeof(*list->items), links_cmp);
    for( int i = 0; i < list->count; i++ )
    {
        if( kept > 0 && strcmp(list->items[kept - 1], list->items[i]) == 0 )
        {
            free(list->items[i]);
            continue;
        }
        list->items[kept++] = list->items[i];
    }
    list->count = kept;
}

static void
links_list_remove(
    struct LinksList* list,
    const char* text)
{
    for( int i = 0; i < list->count; i++ )
        if( strcmp(list->items[i], text) == 0 )
        {
            free(list->items[i]);
            memmove(&list->items[i], &list->items[i + 1], (size_t)(list->count - i - 1) * sizeof(*list->items));
            list->count--;
            return;
        }
}

static int
links_list_has(
    char* const* items,
    int count,
    const char* text)
{
    return count > 0 && bsearch(&text, items, (size_t)count, sizeof(*items), links_cmp) != NULL;
}

/**
 * Every file ending in `ext` under `content_dir`/`rel_dir`, as sscompile
 * --sources walks a directory line: names starting '.' are skipped, and a
 * folder below the root that holds `.revision` (another world's, another
 * revision's) is not entered. `skip_generated`: leave out *.generated.*.
 */
static void
links_walk(
    const char* content_dir,
    const char* rel_dir,
    const char* ext,
    int is_root,
    struct LinksList* out)
{
    char path[1400];
    DIR* handle;
    struct dirent* entry;

    snprintf(path, sizeof(path), "%s/%s", content_dir, rel_dir);
    if( !is_root )
    {
        char marker[1450];
        snprintf(marker, sizeof(marker), "%s/.revision", path);
        if( links_is_file(marker) )
            return;
    }
    handle = opendir(path);
    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char rel[1400];
        char full[2900];

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(rel, sizeof(rel), "%s/%s", rel_dir, entry->d_name);
        snprintf(full, sizeof(full), "%s/%s", content_dir, rel);
        if( links_is_dir(full) )
        {
            links_walk(content_dir, rel, ext, 0, out);
            continue;
        }
        if( links_ends_with(entry->d_name, ext) && strlen(rel) < TORIRSMAPED_LINKS_PATH_MAX )
            links_list_add(out, rel);
    }
    closedir(handle);
}

/** `line` with the blanks at both ends cut off, in place. */
static char*
links_trim(char* line)
{
    size_t n;
    while( *line == ' ' || *line == '\t' )
        line++;
    n = strlen(line);
    while( n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t') )
        line[--n] = '\0';
    return line;
}

/** A path list's word `index` (space separated) into out; 0 past the end. */
static int
links_word(
    const char* list,
    int index,
    char* out,
    size_t out_size)
{
    const char* at = list;

    for( int i = 0;; i++ )
    {
        const char* end;
        while( *at == ' ' || *at == '\t' )
            at++;
        if( !*at )
            return 0;
        end = at;
        while( *end && *end != ' ' && *end != '\t' )
            end++;
        if( i == index )
        {
            snprintf(out, out_size, "%.*s", (int)(end - at), at);
            return 1;
        }
        at = end;
    }
}

/** `[sources]` key `key` of pack/<world>/pack_revconfig_<world>.ini into out. */
static int
links_revconfig_value(
    const char* content_dir,
    const char* world,
    const char* key,
    char* out,
    size_t out_size)
{
    char rel[300];
    char* text;
    char* at;
    int in_sources = 0;
    int found = 0;

    out[0] = '\0';
    snprintf(rel, sizeof(rel), "pack/%s/pack_revconfig_%s.ini", world, world);
    text = links_read(content_dir, rel, NULL);
    if( !text )
        return 0;
    for( at = text; at && *at; )
    {
        char* next = strchr(at, '\n');
        char* line;
        char* eq;
        if( next )
            *next++ = '\0';
        line = links_trim(at);
        at = next;
        if( line[0] == '[' )
        {
            in_sources = strncmp(line, "[sources]", 9) == 0;
            continue;
        }
        if( !in_sources || line[0] == ';' || line[0] == '#' )
            continue;
        eq = strchr(line, '=');
        if( !eq )
            continue;
        *eq = '\0';
        if( strcmp(links_trim(line), key) == 0 )
        {
            snprintf(out, out_size, "%s", links_trim(eq + 1));
            found = 1;
            break;
        }
    }
    free(text);
    return found;
}

/* ---- the compile set ------------------------------------------------------------- */

int
ToriRSMapEd_CompileSetLoad(
    const char* content_dir,
    const char* world,
    struct ToriRSMapEdCompileSet* out,
    char* why,
    size_t why_size)
{
    return ToriRSMapEd_CompileSetLoadText(content_dir, world, NULL, out, why, why_size);
}

int
ToriRSMapEd_CompileSetLoadText(
    const char* content_dir,
    const char* world,
    const char* sources_text,
    struct ToriRSMapEdCompileSet* out,
    char* why,
    size_t why_size)
{
    char rel[300];
    char value[2048];
    char* text;
    char* at;
    char pending_hash[24] = "";
    struct LinksList files = { 0 };
    struct LinksList spawns = { 0 };
    int arrow_capacity = 0;

    assert(content_dir);
    assert(world);
    assert(out);
    assert(why);
    memset(out, 0, sizeof(*out));
    why[0] = '\0';
    snprintf(out->world, sizeof(out->world), "%s", world);
    out->labelled = strncmp(world, "osrs", 4) == 0 && world[4] >= '0' && world[4] <= '9';
    for( const char* p = world + 4; out->labelled && *p; p++ )
        if( !isdigit((unsigned char)*p) )
            out->labelled = 0;

    if( !links_revconfig_value(content_dir, world, "rev", out->rev, sizeof(out->rev)) )
        snprintf(out->rev, sizeof(out->rev), "%s", world);
    if( links_revconfig_value(content_dir, world, "configs", value, sizeof(value)) )
        for( int i = 0; i < TORIRSMAPED_LINKS_ROOTS_MAX
                        && links_word(value, i, out->config_roots[i], sizeof(out->config_roots[i]));
             i++ )
            out->config_root_count++;
    if( links_revconfig_value(content_dir, world, "spawns", value, sizeof(value)) )
        for( int i = 0; i < TORIRSMAPED_LINKS_ROOTS_MAX
                        && links_word(value, i, out->spawn_roots[i], sizeof(out->spawn_roots[i]));
             i++ )
            out->spawn_root_count++;

    snprintf(rel, sizeof(rel), "pack/%s/scripts.sources", world);
    text = sources_text ? links_strdup(sources_text) : links_read(content_dir, rel, NULL);
    if( !text )
    {
        snprintf(why, why_size, "world %s has no %s", world, rel);
        return 0;
    }
    for( at = text; at && *at; )
    {
        char* next = strchr(at, '\n');
        char* line;
        char* arrow;
        size_t n;

        if( next )
            *next++ = '\0';
        line = links_trim(at);
        at = next;
        n = strlen(line);
        if( n == 0 )
            continue;
        if( line[0] == ';' || line[0] == '#' || (line[0] == '/' && line[1] == '/') )
        {
            /* Make this world's copy writes the official file's hash on the
             * line above its arrow; a later picker compares it. */
            const char* mark = strstr(line, "official-hash ");
            if( mark )
                snprintf(pending_hash, sizeof(pending_hash), "%.16s", mark + 14);
            continue;
        }
        arrow = strstr(line, " -> ");
        if( arrow )
        {
            struct ToriRSMapEdArrow* a;
            if( out->arrow_count == arrow_capacity )
            {
                arrow_capacity = arrow_capacity ? arrow_capacity * 2 : 16;
                out->arrows = realloc(out->arrows, (size_t)arrow_capacity * sizeof(*out->arrows));
                assert(out->arrows);
            }
            a = &out->arrows[out->arrow_count++];
            memset(a, 0, sizeof(*a));
            *arrow = '\0';
            snprintf(a->official, sizeof(a->official), "%s", links_trim(line));
            snprintf(a->copy, sizeof(a->copy), "%s", links_trim(arrow + 4));
            snprintf(a->hash, sizeof(a->hash), "%s", pending_hash);
            pending_hash[0] = '\0';
            continue;
        }
        pending_hash[0] = '\0';
        if( line[n - 1] == '/' )
        {
            line[n - 1] = '\0';
            links_walk(content_dir, line, ".rs2", 1, &files);
        }
        else if( links_ends_with(line, ".rs2") )
            links_list_add(&files, line);
    }
    free(text);
    /* Each arrow: the official file out, the copy in (sscompile requires the
     * copy under a directory line, which walked it already). */
    for( int i = 0; i < out->arrow_count; i++ )
    {
        links_list_remove(&files, out->arrows[i].official);
        if( links_ends_with(out->arrows[i].copy, ".rs2") )
            links_list_add(&files, out->arrows[i].copy);
    }
    links_list_sort(&files);
    out->files = files.items;
    out->file_count = files.count;

    for( int r = 0; r < out->spawn_root_count; r++ )
        links_walk(content_dir, out->spawn_roots[r], ".spawn", 1, &spawns);
    links_list_sort(&spawns);
    out->spawns = spawns.items;
    out->spawn_count = spawns.count;
    return 1;
}

void
ToriRSMapEd_CompileSetFree(struct ToriRSMapEdCompileSet* set)
{
    if( !set )
        return;
    for( int i = 0; i < set->file_count; i++ )
        free(set->files[i]);
    for( int i = 0; i < set->spawn_count; i++ )
        free(set->spawns[i]);
    free(set->files);
    free(set->spawns);
    free(set->arrows);
    memset(set, 0, sizeof(*set));
}

int
ToriRSMapEd_CompileSetHas(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel)
{
    assert(set);
    assert(rel);
    if( links_ends_with(rel, ".spawn") )
        return links_list_has(set->spawns, set->spawn_count, rel);
    return links_list_has(set->files, set->file_count, rel);
}

const struct ToriRSMapEdArrow*
ToriRSMapEd_CompileSetArrowFor(
    const struct ToriRSMapEdCompileSet* set,
    const char* official_rel)
{
    assert(set);
    assert(official_rel);
    for( int i = 0; i < set->arrow_count; i++ )
        if( strcmp(set->arrows[i].official, official_rel) == 0 )
            return &set->arrows[i];
    return NULL;
}

int
ToriRSMapEd_CompileSetRecordRoot(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel)
{
    assert(set);
    assert(rel);
    for( int i = 0; i < set->config_root_count; i++ )
        if( links_under(rel, set->config_roots[i]) )
            return 1;
    return 0;
}

/* ---- the trigger index ------------------------------------------------------------ */

static void
index_add(
    struct ToriRSMapEdTriggerIndex* index,
    const char* trigger,
    size_t trigger_length,
    const char* subject,
    size_t subject_length,
    int file,
    int line)
{
    struct ToriRSMapEdTriggerHeader* h;

    if( trigger_length >= sizeof(h->trigger) || subject_length >= sizeof(h->subject) )
        return;
    if( index->count == index->capacity )
    {
        int const capacity = index->capacity ? index->capacity * 2 : 4096;
        index->headers = realloc(index->headers, (size_t)capacity * sizeof(*index->headers));
        assert(index->headers);
        index->capacity = capacity;
    }
    h = &index->headers[index->count++];
    memcpy(h->trigger, trigger, trigger_length);
    h->trigger[trigger_length] = '\0';
    memcpy(h->subject, subject, subject_length);
    h->subject[subject_length] = '\0';
    h->file = file;
    h->line = line;
}

int
ToriRSMapEd_TriggerIndexBuild(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    struct ToriRSMapEdTriggerIndex* out)
{
    return ToriRSMapEd_TriggerIndexBuildWith(content_dir, set, NULL, NULL, out);
}

int
ToriRSMapEd_TriggerIndexBuildWith(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    ToriRSMapEd_LinksTextFn session_text,
    void* ctx,
    struct ToriRSMapEdTriggerIndex* out)
{
    assert(content_dir);
    assert(set);
    assert(out);
    memset(out, 0, sizeof(*out));
    for( int f = 0; f < set->file_count; f++ )
    {
        char* text = session_text ? session_text(ctx, set->files[f]) : NULL;
        int line = 1;

        if( !text )
            text = links_read(content_dir, set->files[f], NULL);

        if( !text )
            continue;
        for( const char* at = text; *at; line++ )
        {
            const char* end = strchr(at, '\n');
            if( !end )
                end = at + strlen(at);
            if( at[0] == '[' )
            {
                const char* comma = memchr(at, ',', (size_t)(end - at));
                const char* close = memchr(at, ']', (size_t)(end - at));
                if( comma && close && comma < close )
                    index_add(out, at + 1, (size_t)(comma - at - 1), comma + 1, (size_t)(close - comma - 1), f, line);
            }
            at = *end ? end + 1 : end;
        }
        free(text);
    }
    return out->count;
}

void
ToriRSMapEd_TriggerIndexFree(struct ToriRSMapEdTriggerIndex* index)
{
    if( !index )
        return;
    free(index->headers);
    memset(index, 0, sizeof(*index));
}

/* ---- rows --------------------------------------------------------------------------- */

const char*
ToriRSMapEd_LinkTierName(enum ToriRSMapEdLinkTier tier)
{
    static const char* const names[] = { "specific", "category", "global", "mention" };
    assert((int)tier >= 0);
    assert((int)tier <= TORIRSMAPED_LINK_MENTION);
    return names[tier];
}

const char*
ToriRSMapEd_LinkOriginName(enum ToriRSMapEdLinkOrigin origin)
{
    static const char* const names[] = { "own", "own copy", "official", "inherited" };
    assert((int)origin >= 0);
    assert((int)origin <= TORIRSMAPED_LINK_INHERITED);
    return names[origin];
}

enum ToriRSMapEdLinkOrigin
ToriRSMapEd_LinkOrigin(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel)
{
    char own[200];
    char copies[220];
    char own_configs[200];

    assert(set);
    assert(rel);
    snprintf(own, sizeof(own), "server/scripts/%s", set->world);
    snprintf(copies, sizeof(copies), "server/scripts/%s/replaces", set->world);
    snprintf(own_configs, sizeof(own_configs), "configs/%s", set->world);
    if( !set->labelled && links_under(rel, copies) )
        return TORIRSMAPED_LINK_OWN_COPY;
    if( links_under(rel, own) || links_under(rel, own_configs) )
        return TORIRSMAPED_LINK_OWN;
    {
        char rev_scripts[200];
        char rev_configs[200];
        snprintf(rev_scripts, sizeof(rev_scripts), "server/scripts/%s", set->rev);
        snprintf(rev_configs, sizeof(rev_configs), "configs/%s", set->rev);
        if( links_under(rel, rev_scripts) || links_under(rel, rev_configs) )
            return TORIRSMAPED_LINK_OFFICIAL;
    }
    return TORIRSMAPED_LINK_INHERITED;
}

/** The note a row carries for its origin. */
static void
links_origin_note(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel,
    char* out,
    size_t out_size)
{
    enum ToriRSMapEdLinkOrigin const origin = ToriRSMapEd_LinkOrigin(set, rel);

    if( origin == TORIRSMAPED_LINK_OWN )
        snprintf(out, out_size, "%s's own", set->world);
    else if( origin == TORIRSMAPED_LINK_OWN_COPY )
        snprintf(out, out_size, "%s's copy under replaces/", set->world);
    else if( origin == TORIRSMAPED_LINK_OFFICIAL )
        snprintf(out, out_size, "official %s: every world on it compiles it unless it replaces it", set->rev);
    else
    {
        /* server/scripts/<other>/...: name the world whose folder it is. */
        const char* at = links_starts_with(rel, "server/scripts/") ? rel + 15
                         : links_starts_with(rel, "configs/")     ? rel + 8
                                                                  : rel;
        const char* slash = strchr(at, '/');
        snprintf(out, out_size, "%.*s's, which %s's list names", slash ? (int)(slash - at) : (int)strlen(at), at,
            set->world);
    }
}

int
ToriRSMapEd_LinkTriggerTakes(
    const char* type,
    const char* trigger)
{
    assert(type);
    assert(trigger);
    if( strcmp(type, "npc") == 0 )
        return links_starts_with(trigger, "opnpc") || links_starts_with(trigger, "apnpc")
               || links_starts_with(trigger, "ai_");
    if( strcmp(type, "loc") == 0 )
        return links_starts_with(trigger, "oploc") || links_starts_with(trigger, "aploc");
    if( strcmp(type, "obj") == 0 )
        return links_starts_with(trigger, "opobj") || links_starts_with(trigger, "apobj")
               || links_starts_with(trigger, "opheld");
    if( strcmp(type, "com") == 0 )
        return links_starts_with(trigger, "if_") || links_starts_with(trigger, "inv_button");
    return 0;
}

static void
links_fill(
    const struct ToriRSMapEdCompileSet* set,
    const struct ToriRSMapEdTriggerHeader* h,
    enum ToriRSMapEdLinkTier tier,
    struct ToriRSMapEdLink* row)
{
    memset(row, 0, sizeof(*row));
    snprintf(row->header, sizeof(row->header), "[%s,%s]", h->trigger, h->subject);
    snprintf(row->trigger, sizeof(row->trigger), "%s", h->trigger);
    snprintf(row->subject, sizeof(row->subject), "%s", h->subject);
    snprintf(row->rel, sizeof(row->rel), "%s", set->files[h->file]);
    row->line = h->line;
    row->tier = tier;
    row->origin = ToriRSMapEd_LinkOrigin(set, row->rel);
    links_origin_note(set, row->rel, row->note, sizeof(row->note));
}

/** Rows of one trigger ranked: `cands` hold (header index, tier) pairs. */
struct LinksCand
{
    int header;
    int tier;
};

static int
links_cand_cmp(
    const void* a,
    const void* b)
{
    const struct LinksCand* x = a;
    const struct LinksCand* y = b;
    if( x->tier != y->tier )
        return x->tier - y->tier;
    return x->header - y->header;
}

int
ToriRSMapEd_LinksForEntity(
    const struct ToriRSMapEdCompileSet* set,
    const struct ToriRSMapEdTriggerIndex* index,
    const char* type,
    const char* name,
    const char* category,
    struct ToriRSMapEdLink* out,
    int max)
{
    char cat[TORIRSMAPED_LINKS_NAME_MAX + 2] = "";
    struct LinksCand* cands;
    int cand_count = 0;
    int count = 0;
    char done[64][32];
    int done_count = 0;
    struct ToriRSMapEdLink* shadowed;
    int shadowed_count = 0;

    assert(set);
    assert(index);
    assert(type);
    assert(name);
    assert(out || max == 0);
    if( category && category[0] )
        snprintf(cat, sizeof(cat), "%s%s", category[0] == '_' ? "" : "_", category);
    cands = malloc((size_t)(index->count + 1) * sizeof(*cands));
    assert(cands);
    for( int i = 0; i < index->count; i++ )
    {
        const struct ToriRSMapEdTriggerHeader* h = &index->headers[i];
        int tier = -1;
        if( !ToriRSMapEd_LinkTriggerTakes(type, h->trigger) )
            continue;
        if( strcmp(h->subject, name) == 0 )
            tier = TORIRSMAPED_LINK_SPECIFIC;
        else if( cat[0] && strcmp(h->subject, cat) == 0 )
            tier = TORIRSMAPED_LINK_CATEGORY;
        /* [opheldu,_] is never asked for (torirs_server_scripts.c, the
         * four-rung ladder): a wildcard would answer every use-with. */
        else if( strcmp(h->subject, "_") == 0 && strcmp(h->trigger, "opheldu") != 0 )
            tier = TORIRSMAPED_LINK_GLOBAL;
        if( tier < 0 )
            continue;
        cands[cand_count].header = i;
        cands[cand_count].tier = tier;
        cand_count++;
    }
    qsort(cands, (size_t)cand_count, sizeof(*cands), links_cand_cmp);
    shadowed = malloc((size_t)(cand_count + 1) * sizeof(*shadowed));
    assert(shadowed);
    /* Per trigger, the best-ranked candidate is the effective one. A global
     * handler only answers when the trigger has no better rung, and a
     * trigger with only a global rung is listed too (it does run). */
    for( int c = 0; c < cand_count; c++ )
    {
        const struct ToriRSMapEdTriggerHeader* h = &index->headers[cands[c].header];
        int seen = 0;
        for( int d = 0; d < done_count && !seen; d++ )
            seen = strcmp(done[d], h->trigger) == 0;
        if( !seen && done_count < 64 )
        {
            snprintf(done[done_count++], sizeof(done[0]), "%s", h->trigger);
            if( count < max )
            {
                links_fill(set, h, (enum ToriRSMapEdLinkTier)cands[c].tier, &out[count]);
                out[count].effective = 1;
                count++;
            }
        }
        else
            links_fill(set, h, (enum ToriRSMapEdLinkTier)cands[c].tier, &shadowed[shadowed_count++]);
    }
    /* Globals that only shadow nothing are noise in a picker for one entity:
     * keep shadowed globals out, keep shadowed specific/category rows (a
     * duplicate declaration, a category under a specific). */
    for( int s = 0; s < shadowed_count && count < max; s++ )
    {
        if( shadowed[s].tier == TORIRSMAPED_LINK_GLOBAL )
            continue;
        out[count++] = shadowed[s];
    }
    free(shadowed);
    free(cands);
    return count;
}

/* ---- config entries ----------------------------------------------------------------- */

/** Every `[name]` line of `rel` appended as a config row of `rank`. */
static int
links_config_scan(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* rel,
    const char* name,
    int rank,
    struct ToriRSMapEdLink* out,
    int count,
    int max)
{
    size_t length;
    char* text;
    char needle[TORIRSMAPED_LINKS_NAME_MAX + 4];
    size_t needle_length;
    int line = 1;
    const char* scanned = NULL;

    if( count >= max )
        return count;
    text = links_read(content_dir, rel, &length);
    if( !text )
        return count;
    needle_length = (size_t)snprintf(needle, sizeof(needle), "[%s]", name);
    for( const char* at = text; at && count < max; )
    {
        const char* hit = strstr(at, needle);
        const char* after;
        if( !hit )
            break;
        after = hit + needle_length;
        if( (hit == text || hit[-1] == '\n') && (*after == '\n' || *after == '\r' || *after == '\0'
                                                    || *after == ' ' || *after == '\t') )
        {
            struct ToriRSMapEdLink* row = &out[count++];
            for( const char* p = scanned ? scanned : text; p < hit; p++ )
                if( *p == '\n' )
                    line++;
            scanned = hit;
            memset(row, 0, sizeof(*row));
            snprintf(row->header, sizeof(row->header), "[%s]", name);
            snprintf(row->subject, sizeof(row->subject), "%s", name);
            snprintf(row->rel, sizeof(row->rel), "%s", rel);
            row->line = line;
            row->tier = TORIRSMAPED_LINK_MENTION;
            row->origin = ToriRSMapEd_LinkOrigin(set, rel);
            row->config_rank = rank;
            if( rank == 1 )
                snprintf(row->note, sizeof(row->note), "%s's own record", set->world);
            else if( rank == 2 )
                snprintf(row->note, sizeof(row->note), "%s's own server section", set->world);
            else if( rank == 3 )
                links_origin_note(set, rel, row->note, sizeof(row->note));
            else if( rank == 4 )
                snprintf(row->note, sizeof(row->note),
                    "the cache record: shared by every world on %s, read-only for one world", set->rev);
            else
                snprintf(row->note, sizeof(row->note), "generated: a tool rewrites it");
        }
        at = after;
    }
    free(text);
    return count;
}

int
ToriRSMapEd_LinksConfig(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    struct ToriRSMapEdLink* out,
    int max)
{
    struct LinksList files = { 0 };
    char ext[40];
    char own_configs[200];
    char own_scripts[200];
    char cache[200];
    char rev_configs[200];
    int count = 0;

    assert(content_dir);
    assert(set);
    assert(type);
    assert(name);
    assert(out || max == 0);
    snprintf(ext, sizeof(ext), ".%s", type);
    snprintf(own_configs, sizeof(own_configs), "configs/%s", set->world);
    snprintf(own_scripts, sizeof(own_scripts), "server/scripts/%s", set->world);
    snprintf(cache, sizeof(cache), "configs/%s/all.%s", set->rev, type);
    snprintf(rev_configs, sizeof(rev_configs), "configs/%s", set->rev);
    /* Every record file of the type under every root, by extension: a record
     * file may sit anywhere under a root, not only in a configs/ folder. */
    for( int r = 0; r < set->config_root_count; r++ )
        links_walk(content_dir, set->config_roots[r], ext, 1, &files);
    links_list_sort(&files);
    for( int rank = 1; rank <= 5; rank++ )
        for( int i = 0; i < files.count; i++ )
        {
            const char* rel = files.items[i];
            int const generated = strstr(rel, ".generated.") != NULL;
            int file_rank;
            if( generated )
                file_rank = 5;
            else if( !set->labelled && links_under(rel, own_configs) )
                file_rank = 1;
            else if( !set->labelled && links_under(rel, own_scripts) )
                file_rank = 2;
            else if( strcmp(rel, cache) == 0 || links_under(rel, rev_configs) )
                /* The revision's own record files (all.<type>, examine.<type>):
                 * Jagex's, shared by every world on it. */
                file_rank = 4;
            else
                file_rank = 3;
            if( file_rank == rank )
                count = links_config_scan(content_dir, set, rel, name, rank, out, count, max);
        }
    {
        /* The cache record: configs/<rev>/all.<type> sits under a root that
         * the walk above lists as a file of the type only when the root is
         * configs/<rev>; say it once either way. */
        int listed = 0;
        for( int i = 0; i < count; i++ )
            listed |= out[i].config_rank == 4;
        if( !listed && !links_list_has(files.items, files.count, cache) )
        {
            /* Ranks after 4 move down one to make room in order. */
            struct ToriRSMapEdLink tail[8];
            int tail_count = 0;
            int keep = count;
            for( int i = 0; i < count; i++ )
                if( out[i].config_rank == 5 && tail_count < 8 )
                {
                    if( keep == count )
                        keep = i;
                    tail[tail_count++] = out[i];
                }
            if( keep < count )
                count = keep;
            count = links_config_scan(content_dir, set, cache, name, 4, out, count, max);
            for( int t = 0; t < tail_count && count < max; t++ )
                out[count++] = tail[t];
        }
    }
    for( int i = 0; i < files.count; i++ )
        free(files.items[i]);
    free(files.items);
    return count;
}

/* ---- spawn rows --------------------------------------------------------------------- */

/** Every spawn row of the world's spawn files that `want` accepts. */
typedef int (*links_spawn_fn)(void* user, const char* name, int is_obj, int x, int z, int level);

static int
links_spawn_scan(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    links_spawn_fn want,
    void* user,
    struct ToriRSMapEdLink* out,
    int count,
    int max)
{
    for( int f = 0; f < set->spawn_count && count < max; f++ )
    {
        char* text = links_read(content_dir, set->spawns[f], NULL);
        int is_obj = 0;
        int line = 1;

        if( !text )
            continue;
        for( char* at = text; at && *at && count < max; line++ )
        {
            char* next = strchr(at, '\n');
            char name[TORIRSMAPED_LINKS_NAME_MAX];
            int x;
            int z;
            int level;
            if( next )
                *next++ = '\0';
            if( strncmp(at, "====", 4) == 0 )
                is_obj = strstr(at, "OBJ") != NULL;
            else if( at[0] != '/' && sscanf(at, "%95s %d %d %d", name, &x, &z, &level) == 4
                     && want(user, name, is_obj, x, z, level) )
            {
                struct ToriRSMapEdLink* row = &out[count++];
                memset(row, 0, sizeof(*row));
                snprintf(row->header, sizeof(row->header), "spawn %s %s %d %d %d", is_obj ? "obj" : "npc", name, x, z,
                    level);
                snprintf(row->subject, sizeof(row->subject), "%s", name);
                snprintf(row->rel, sizeof(row->rel), "%s", set->spawns[f]);
                row->line = line;
                row->tier = TORIRSMAPED_LINK_MENTION;
                row->origin = ToriRSMapEd_LinkOrigin(set, row->rel);
                links_origin_note(set, row->rel, row->note, sizeof(row->note));
            }
            at = next;
        }
        free(text);
    }
    return count;
}

struct LinksSpawnWant
{
    const char* name;
    int is_obj;
    int x;
    int z;
    int level;
    int on_tile;
};

static int
links_spawn_by_name(
    void* user,
    const char* name,
    int is_obj,
    int x,
    int z,
    int level)
{
    struct LinksSpawnWant* want = user;
    int const tile = x == want->x && z == want->z && level == want->level;
    if( strcmp(name, want->name) != 0 || is_obj != want->is_obj )
        return 0;
    return want->on_tile ? tile : 1;
}

static int
links_spawn_on_tile(
    void* user,
    const char* name,
    int is_obj,
    int x,
    int z,
    int level)
{
    struct LinksSpawnWant* want = user;
    (void)name;
    (void)is_obj;
    return x == want->x && z == want->z && level == want->level;
}

int
ToriRSMapEd_LinksSpawns(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    int x,
    int z,
    int level,
    struct ToriRSMapEdLink* out,
    int max)
{
    struct LinksSpawnWant want;
    int count = 0;

    assert(content_dir);
    assert(set);
    assert(type);
    assert(name);
    assert(out || max == 0);
    want.name = name;
    want.is_obj = strcmp(type, "obj") == 0;
    want.x = x;
    want.z = z;
    want.level = level;
    want.on_tile = x >= 0;
    if( want.on_tile )
        count = links_spawn_scan(content_dir, set, links_spawn_by_name, &want, out, count, max);
    want.on_tile = 0;
    {
        int const first_pass = count;
        int const all = links_spawn_scan(content_dir, set, links_spawn_by_name, &want, out, count, max);
        /* The on-tile rows were listed first; drop their repeats. */
        int kept = first_pass;
        for( int i = first_pass; i < all; i++ )
        {
            int repeat = 0;
            for( int j = 0; j < first_pass && !repeat; j++ )
                repeat = out[j].line == out[i].line && strcmp(out[j].rel, out[i].rel) == 0;
            if( !repeat )
                out[kept++] = out[i];
        }
        count = kept;
    }
    return count;
}

/* ---- what is here ------------------------------------------------------------------- */

/** Coordinate literals naming the tile, its chunk or its square in `rel`. */
static int
links_coord_scan(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* rel,
    int x,
    int z,
    int level,
    struct ToriRSMapEdLink* out,
    int count,
    int max)
{
    char square[32];
    size_t square_length;
    char* text;
    int line = 1;
    const char* counted;

    if( count >= max )
        return count;
    text = links_read(content_dir, rel, NULL);
    if( !text )
        return count;
    square_length = (size_t)snprintf(square, sizeof(square), "%d_%d_%d", level, x >> 6, z >> 6);
    counted = text;
    for( const char* at = text; count < max; )
    {
        const char* hit = strstr(at, square);
        const char* after;
        int lx = -1;
        int lz = -1;
        int consumed = 0;
        const char* what = NULL;
        if( !hit )
            break;
        after = hit + square_length;
        at = after;
        /* A whole token: nothing of a longer number or name before it. */
        if( hit > text && (isalnum((unsigned char)hit[-1]) || hit[-1] == '_') )
            continue;
        if( after[0] == '_' && sscanf(after, "_%d_%d%n", &lx, &lz, &consumed) == 2 )
        {
            const char* end = after + consumed;
            if( isalnum((unsigned char)*end) || *end == '_' )
                continue;
            if( lx == (x & 63) && lz == (z & 63) )
                what = "tile";
            else if( (lx >> 3) == ((x & 63) >> 3) && (lz >> 3) == ((z & 63) >> 3) )
                what = "chunk";
            else
                continue;
        }
        else if( isalnum((unsigned char)after[0]) || after[0] == '_' )
            continue;
        else
            what = "square";
        for( const char* p = counted; p < hit; p++ )
            if( *p == '\n' )
                line++;
        counted = hit;
        {
            /* The header row itself is listed by the trigger lookup. */
            const char* line_start = hit;
            const char* line_end;
            struct ToriRSMapEdLink* row;
            while( line_start > text && line_start[-1] != '\n' )
                line_start--;
            if( line_start[0] == '[' )
                continue;
            line_end = strchr(hit, '\n');
            if( !line_end )
                line_end = hit + strlen(hit);
            row = &out[count++];
            memset(row, 0, sizeof(*row));
            while( *line_start == ' ' || *line_start == '\t' )
                line_start++;
            snprintf(row->header, sizeof(row->header), "%s literal: %.*s", what,
                (int)(line_end - line_start > 120 ? 120 : line_end - line_start), line_start);
            snprintf(row->rel, sizeof(row->rel), "%s", rel);
            row->line = line;
            row->tier = TORIRSMAPED_LINK_MENTION;
            row->origin = ToriRSMapEd_LinkOrigin(set, rel);
            links_origin_note(set, rel, row->note, sizeof(row->note));
        }
    }
    free(text);
    return count;
}

int
ToriRSMapEd_LinksTile(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const struct ToriRSMapEdTriggerIndex* index,
    int x,
    int z,
    int level,
    struct ToriRSMapEdLink* out,
    int max)
{
    char zone[48];
    char mapzone[32];
    int count = 0;
    struct LinksSpawnWant want;

    assert(content_dir);
    assert(set);
    assert(index);
    assert(out || max == 0);
    snprintf(zone, sizeof(zone), "%d_%d_%d_%d_%d", level, x >> 6, z >> 6, (x & 63) & ~7, (z & 63) & ~7);
    snprintf(mapzone, sizeof(mapzone), "%d_%d_%d", level, x >> 6, z >> 6);
    for( int i = 0; i < index->count && count < max; i++ )
    {
        const struct ToriRSMapEdTriggerHeader* h = &index->headers[i];
        int const is_zone = (strcmp(h->trigger, "zone") == 0 || strcmp(h->trigger, "zoneexit") == 0)
                            && strcmp(h->subject, zone) == 0;
        int const is_mapzone = (strcmp(h->trigger, "mapzone") == 0 || strcmp(h->trigger, "mapzoneexit") == 0)
                               && strcmp(h->subject, mapzone) == 0;
        if( !is_zone && !is_mapzone )
            continue;
        links_fill(set, h, TORIRSMAPED_LINK_SPECIFIC, &out[count]);
        out[count].effective = 1;
        count++;
    }
    for( int f = 0; f < set->file_count && count < max; f++ )
        count = links_coord_scan(content_dir, set, set->files[f], x, z, level, out, count, max);
    {
        /* Record data under the world's roots (a coord= field). The cache's
         * blocks are Jagex's and hold no map coordinates worth a row. */
        struct LinksList files = { 0 };
        static const char* const k_exts[] = { ".npc", ".loc", ".obj", ".enum", ".struct", ".dbrow", ".param",
            ".inv" };
        for( int r = 0; r < set->config_root_count; r++ )
        {
            char rev_configs[200];
            snprintf(rev_configs, sizeof(rev_configs), "configs/%s", set->rev);
            if( strcmp(set->config_roots[r], rev_configs) == 0 )
                continue;
            for( size_t e = 0; e < sizeof(k_exts) / sizeof(k_exts[0]); e++ )
                links_walk(content_dir, set->config_roots[r], k_exts[e], 1, &files);
        }
        links_list_sort(&files);
        for( int i = 0; i < files.count && count < max; i++ )
            count = links_coord_scan(content_dir, set, files.items[i], x, z, level, out, count, max);
        for( int i = 0; i < files.count; i++ )
            free(files.items[i]);
        free(files.items);
    }
    want.name = NULL;
    want.is_obj = 0;
    want.x = x;
    want.z = z;
    want.level = level;
    want.on_tile = 1;
    count = links_spawn_scan(content_dir, set, links_spawn_on_tile, &want, out, count, max);
    return count;
}

/* ---- where a new trigger goes --------------------------------------------------------- */

/** The world's own folder, the one it writes: server/scripts/<world>. */
static void
links_own_root(
    const struct ToriRSMapEdCompileSet* set,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "server/scripts/%s", set->world);
}

/** The record file under configs/<world>/ or server/scripts/<world>/ that
 *  states `[name]` of `type`, or "" when the world authored none. */
static void
links_own_record_file(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    char* out,
    size_t out_size)
{
    struct ToriRSMapEdLink rows[8];
    int const n = ToriRSMapEd_LinksConfig(content_dir, set, type, name, rows, 8);

    out[0] = '\0';
    for( int i = 0; i < n; i++ )
        if( rows[i].config_rank == 1 || rows[i].config_rank == 2 )
        {
            snprintf(out, out_size, "%s", rows[i].rel);
            return;
        }
}

/** Every `[name]` of a record file (siblings of a record). */
static int
links_record_names(
    const char* content_dir,
    const char* rel,
    char (*out)[TORIRSMAPED_LINKS_NAME_MAX],
    int max)
{
    char* text = links_read(content_dir, rel, NULL);
    int count = 0;

    if( !text )
        return 0;
    for( const char* at = text; *at && count < max; )
    {
        const char* end = strchr(at, '\n');
        if( !end )
            end = at + strlen(at);
        if( at[0] == '[' )
        {
            const char* close = memchr(at, ']', (size_t)(end - at));
            if( close && (size_t)(close - at - 1) < TORIRSMAPED_LINKS_NAME_MAX )
            {
                snprintf(out[count], TORIRSMAPED_LINKS_NAME_MAX, "%.*s", (int)(close - at - 1), at + 1);
                count++;
            }
        }
        at = *end ? end + 1 : end;
    }
    free(text);
    return count;
}

int
ToriRSMapEd_LinksPlanAdd(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const struct ToriRSMapEdTriggerIndex* index,
    const char* type,
    const char* name,
    const char* category,
    const char* trigger,
    const char* feature,
    const char* quest,
    struct ToriRSMapEdAddPlan* out)
{
    char own[200];
    char record[TORIRSMAPED_LINKS_PATH_MAX];
    const char* shared = "";
    char shared_text[160];

    assert(content_dir);
    assert(set);
    assert(index);
    assert(type);
    assert(trigger);
    assert(out);
    memset(out, 0, sizeof(*out));
    links_own_root(set, own, sizeof(own));
    if( set->labelled )
    {
        snprintf(shared_text, sizeof(shared_text),
            " %s is a labelled revision: every world built on it compiles this file", set->world);
        shared = shared_text;
    }

    if( !name || !name[0] )
    {
        /* 5. a quest context. */
        if( !quest || !quest[0] )
        {
            snprintf(out->note, sizeof(out->note), "Add trigger needs an entity or a quest");
            return 0;
        }
        out->rule = 5;
        snprintf(out->rel, sizeof(out->rel), "%s/quests/quest_%s/scripts/quest_%s.rs2", own, quest, quest);
        snprintf(out->header, sizeof(out->header), "[%s,%s]", trigger, quest);
        snprintf(out->note, sizeof(out->note), "the quest's own script.%s", shared);
        return out->rule;
    }
    snprintf(out->header, sizeof(out->header), "[%s,%s]", trigger, name);

    /* 1. the entity already has triggers in a file this world owns. */
    for( int i = 0; i < index->count; i++ )
    {
        const struct ToriRSMapEdTriggerHeader* h = &index->headers[i];
        const char* rel = set->files[h->file];
        if( strcmp(h->subject, name) != 0 || !links_under(rel, own) )
            continue;
        if( strcmp(h->trigger, trigger) == 0 )
        {
            out->rule = 0;
            snprintf(out->rel, sizeof(out->rel), "%s", rel);
            snprintf(out->copy_of, sizeof(out->copy_of), "%s", rel);
            out->copy_line = h->line;
            snprintf(out->note, sizeof(out->note), "%s is already declared at %s:%d: open it instead", out->header,
                rel, h->line);
            return 0;
        }
        if( out->rule == 1 )
            continue;
        out->rule = 1;
        snprintf(out->rel, sizeof(out->rel), "%s", rel);
        snprintf(out->note, sizeof(out->note), "appended beside %s's other triggers in %s's own file.%s", name,
            set->world, shared);
        /* Keep looking for the same trigger: a second declaration is refused. */
    }
    if( out->rule == 1 )
        return 1;

    /* 2. the world's own record: its feature's scripts/ folder. */
    links_own_record_file(content_dir, set, type, name, record, sizeof(record));
    if( record[0] && !set->labelled )
    {
        char feat[TORIRSMAPED_LINKS_NAME_MAX];
        char siblings[256][TORIRSMAPED_LINKS_NAME_MAX];
        int sibling_count;
        const char* base;
        if( links_starts_with(record, "configs/") )
        {
            /* configs/torirs/thistle.npc -> thistle */
            const char* dot;
            base = strrchr(record, '/');
            base = base ? base + 1 : record;
            dot = strchr(base, '.');
            snprintf(feat, sizeof(feat), "%.*s", dot ? (int)(dot - base) : (int)strlen(base), base);
        }
        else
        {
            /* server/scripts/torirs/halloween2026/... -> halloween2026 */
            const char* at = record + strlen(own) + 1;
            const char* slash = strchr(at, '/');
            snprintf(feat, sizeof(feat), "%.*s", slash ? (int)(slash - at) : (int)strlen(at), at);
        }
        out->rule = 2;
        snprintf(out->rel, sizeof(out->rel), "%s/%s/scripts/%s.rs2", own, feat, feat);
        sibling_count = links_record_names(content_dir, record, siblings, 256);
        {
            char folder[300];
            snprintf(folder, sizeof(folder), "%s/%s", own, feat);
            for( int i = 0; i < index->count; i++ )
            {
                const struct ToriRSMapEdTriggerHeader* h = &index->headers[i];
                const char* rel = set->files[h->file];
                int sibling = 0;
                if( !links_under(rel, folder) )
                    continue;
                for( int s = 0; s < sibling_count && !sibling; s++ )
                    sibling = strcmp(siblings[s], h->subject) == 0;
                if( sibling )
                {
                    snprintf(out->rel, sizeof(out->rel), "%s", rel);
                    break;
                }
            }
        }
        snprintf(out->note, sizeof(out->note), "%s is %s's own record (%s): its feature %s's scripts", name,
            set->world, record, feat);
        return 2;
    }

    /* 3 / 4. an official entity. */
    for( int i = 0; i < index->count; i++ )
    {
        const struct ToriRSMapEdTriggerHeader* h = &index->headers[i];
        if( strcmp(h->trigger, trigger) == 0 && strcmp(h->subject, name) == 0 )
        {
            out->rule = 4;
            snprintf(out->copy_of, sizeof(out->copy_of), "%s", set->files[h->file]);
            out->copy_line = h->line;
            snprintf(out->rel, sizeof(out->rel), "%s", set->files[h->file]);
            snprintf(out->note, sizeof(out->note),
                "%s is already declared in %s:%d, which is not %s's own: a second declaration would not compile. "
                "Make this world's copy of that file instead",
                out->header, set->files[h->file], h->line, set->world);
            return 4;
        }
    }
    {
        char feat[TORIRSMAPED_LINKS_NAME_MAX] = "";
        char by_category[200] = "";
        if( feature && feature[0] )
            snprintf(feat, sizeof(feat), "%s", feature);
        else
        {
            /* The world's first feature folder (not replaces/). */
            char path[1400];
            DIR* handle;
            struct dirent* entry;
            snprintf(path, sizeof(path), "%s/%s", content_dir, own);
            handle = opendir(path);
            while( handle && (entry = readdir(handle)) != NULL )
            {
                char full[2900];
                if( entry->d_name[0] == '.' || strcmp(entry->d_name, "replaces") == 0
                    || strncmp(entry->d_name, "build", 5) == 0 )
                    continue;
                snprintf(full, sizeof(full), "%s/%s", path, entry->d_name);
                if( !links_is_dir(full) )
                    continue;
                if( !feat[0] || strcmp(entry->d_name, feat) < 0 )
                    snprintf(feat, sizeof(feat), "%s", entry->d_name);
            }
            if( handle )
                closedir(handle);
            if( !feat[0] )
                snprintf(feat, sizeof(feat), "%s", set->world);
        }
        if( category && category[0] )
        {
            char cat[TORIRSMAPED_LINKS_NAME_MAX + 2];
            snprintf(cat, sizeof(cat), "%s%s", category[0] == '_' ? "" : "_", category);
            for( int i = 0; i < index->count; i++ )
                if( strcmp(index->headers[i].trigger, trigger) == 0 && strcmp(index->headers[i].subject, cat) == 0 )
                {
                    snprintf(by_category, sizeof(by_category), " It overrides [%s,%s] for this %s only, in %s", trigger,
                        cat, type, set->labelled ? "every world on it" : set->world);
                    break;
                }
        }
        out->rule = 3;
        snprintf(out->rel, sizeof(out->rel), "%s/%s/scripts/%s.rs2", own, feat, feat);
        snprintf(out->note, sizeof(out->note), "a specific handler in %s's feature %s (feature=<name> picks another).%s%s",
            set->world, feat, by_category, shared);
        return 3;
    }
}

/* ---- Make this world's copy --------------------------------------------------------- */

int
ToriRSMapEd_LinksFileHash(
    const char* content_dir,
    const char* rel,
    char out[17])
{
    size_t length;
    char* text = links_read(content_dir, rel, &length);
    uint64_t hash = 1469598103934665603ull;

    out[0] = '\0';
    if( !text )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        hash ^= (unsigned char)text[i];
        hash *= 1099511628211ull;
    }
    free(text);
    snprintf(out, 17, "%016llx", (unsigned long long)hash);
    return 1;
}

int
ToriRSMapEd_LinksOfficialChanged(
    const char* content_dir,
    const struct ToriRSMapEdArrow* arrow)
{
    char now[17];

    assert(content_dir);
    assert(arrow);
    if( !arrow->hash[0] || !ToriRSMapEd_LinksFileHash(content_dir, arrow->official, now) )
        return 0;
    return strcmp(now, arrow->hash) != 0;
}

enum ToriRSMapEdCopyStatus
ToriRSMapEd_LinksPlanCopy(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* official_rel,
    struct ToriRSMapEdCopyPlan* out)
{
    char rev_root[200];
    const struct ToriRSMapEdArrow* arrow;

    assert(content_dir);
    assert(set);
    assert(official_rel);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->status = TORIRSMAPED_COPY_REFUSED;
    snprintf(out->official, sizeof(out->official), "%s", official_rel);
    snprintf(rev_root, sizeof(rev_root), "server/scripts/%s", set->rev);
    if( set->labelled )
    {
        snprintf(out->why, sizeof(out->why),
            "%s is a labelled revision: its scripts are its own, edit %s itself (every world on %s compiles it)",
            set->world, official_rel, set->world);
        return out->status;
    }
    if( links_ends_with(official_rel, ".spawn") )
    {
        snprintf(out->why, sizeof(out->why),
            "a .spawn is read from the spawn roots by folder, and the packer reads no arrow lines: a copy would "
            "spawn twice. Add the rows to %s's own spawn file instead",
            set->world);
        return out->status;
    }
    if( !links_ends_with(official_rel, ".rs2") )
    {
        snprintf(out->why, sizeof(out->why), "only an .rs2 can be replaced by a copy (%s is not one)", official_rel);
        return out->status;
    }
    arrow = ToriRSMapEd_CompileSetArrowFor(set, official_rel);
    if( arrow )
    {
        out->status = TORIRSMAPED_COPY_ALREADY;
        snprintf(out->copy, sizeof(out->copy), "%s", arrow->copy);
        snprintf(out->why, sizeof(out->why), "%s already compiles its copy %s", set->world, arrow->copy);
        return out->status;
    }
    if( !links_under(official_rel, rev_root) )
    {
        snprintf(out->why, sizeof(out->why), "%s is not an official %s file (not under %s/)", official_rel, set->rev,
            rev_root);
        return out->status;
    }
    if( !ToriRSMapEd_CompileSetHas(set, official_rel) )
    {
        snprintf(out->why, sizeof(out->why), "%s does not compile %s", set->world, official_rel);
        return out->status;
    }
    if( !ToriRSMapEd_LinksFileHash(content_dir, official_rel, out->hash) )
    {
        snprintf(out->why, sizeof(out->why), "%s cannot be read", official_rel);
        return out->status;
    }
    snprintf(out->copy, sizeof(out->copy), "server/scripts/%s/replaces/%s", set->world,
        official_rel + strlen(rev_root) + 1);
    snprintf(out->sources_text, sizeof(out->sources_text), "// official-hash %s of %s when the copy was made\n%s -> %s\n",
        out->hash, official_rel, official_rel, out->copy);
    {
        /* Another world whose list names this world's folder compiles the
         * copy too, and must restate the arrow or it compiles both. */
        char path[1400];
        DIR* handle;
        struct dirent* entry;
        char line[200];
        snprintf(path, sizeof(path), "%s/pack", content_dir);
        snprintf(line, sizeof(line), "server/scripts/%s/", set->world);
        handle = opendir(path);
        while( handle && (entry = readdir(handle)) != NULL )
        {
            char rel[400];
            char* text;
            if( entry->d_name[0] == '.' || strcmp(entry->d_name, set->world) == 0 )
                continue;
            snprintf(rel, sizeof(rel), "pack/%s/scripts.sources", entry->d_name);
            text = links_read(content_dir, rel, NULL);
            if( !text )
                continue;
            for( char* at = strstr(text, line); at; at = strstr(at + 1, line) )
                if( (at == text || at[-1] == '\n') && (at[strlen(line)] == '\n' || at[strlen(line)] == '\r'
                                                         || at[strlen(line)] == '\0') )
                {
                    snprintf(out->restate_in, sizeof(out->restate_in), "%s", entry->d_name);
                    break;
                }
            free(text);
            if( out->restate_in[0] )
                break;
        }
        if( handle )
            closedir(handle);
    }
    out->status = TORIRSMAPED_COPY_OK;
    return out->status;
}
