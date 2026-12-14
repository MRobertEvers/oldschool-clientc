/*
 * Editor links: what a world compiles, and the triggers, config entries,
 * spawn rows and new-trigger targets found through it. torirs_maped_links.h
 * has the contract.
 */

#include "torirsmaped/torirs_maped_links.h"
#include "torirsmaped/torirs_maped_dirlist.h"

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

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
    struct TRDirList handle;
    struct TRDirEntry entry;

    snprintf(path, sizeof(path), "%s/%s", content_dir, rel_dir);
    if( !is_root )
    {
        char marker[1450];
        snprintf(marker, sizeof(marker), "%s/.revision", path);
        if( links_is_file(marker) )
            return;
    }
    /* The listing says which entries are folders (TRDirList): no stat per
     * file on Windows, nor where readdir knows the kind. */
    if( !TRDir_Open(&handle, path) )
        return;
    while( TRDir_Next(&handle, &entry) )
    {
        char rel[1400];
        int is_dir = entry.is_dir;

        if( entry.name[0] == '.' )
            continue;
        snprintf(rel, sizeof(rel), "%s/%s", rel_dir, entry.name);
        if( is_dir < 0 )
        {
            char full[2900];
            snprintf(full, sizeof(full), "%s/%s", content_dir, rel);
            is_dir = links_is_dir(full);
        }
        if( is_dir )
        {
            links_walk(content_dir, rel, ext, 0, out);
            continue;
        }
        if( links_ends_with(entry.name, ext) && strlen(rel) < TORIRSMAPED_LINKS_PATH_MAX )
            links_list_add(out, rel);
    }
    TRDir_Close(&handle);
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

/** The `[trigger,subject]` headers of one file's text (a line starting `[`,
 *  as the compiler reads one), as file `f`. */
static void
index_text(
    struct ToriRSMapEdTriggerIndex* out,
    const char* text,
    int f)
{
    int line = 1;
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
        if( !text )
            text = links_read(content_dir, set->files[f], NULL);

        if( !text )
            continue;
        index_text(out, text, f);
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

/** One config row: `[name]` at `rel`:`line`, of `rank`. */
static void
links_config_row(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel,
    const char* name,
    int rank,
    int line,
    struct ToriRSMapEdLink* row)
{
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

/** A record file's rank for `set`'s world (LinksConfig's order). */
static int
links_config_rank(
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* rel)
{
    char own_configs[200];
    char own_scripts[200];
    char cache[200];
    char rev_configs[200];
    snprintf(own_configs, sizeof(own_configs), "configs/%s", set->world);
    snprintf(own_scripts, sizeof(own_scripts), "server/scripts/%s", set->world);
    snprintf(cache, sizeof(cache), "configs/%s/all.%s", set->rev, type);
    snprintf(rev_configs, sizeof(rev_configs), "configs/%s", set->rev);
    if( strstr(rel, ".generated.") != NULL )
        return 5;
    if( !set->labelled && links_under(rel, own_configs) )
        return 1;
    if( !set->labelled && links_under(rel, own_scripts) )
        return 2;
    if( strcmp(rel, cache) == 0 || links_under(rel, rev_configs) )
        return 4;
    return 3;
}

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
            for( const char* p = scanned ? scanned : text; p < hit; p++ )
                if( *p == '\n' )
                    line++;
            scanned = hit;
            links_config_row(set, rel, name, rank, line, &out[count++]);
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
            /* The revision's own record files (all.<type>, examine.<type>)
             * are rank 4: Jagex's, shared by every world on it. */
            int const file_rank = links_config_rank(set, type, rel);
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

/* ---- the saved state (torirs_maped_links.h, "The links' saved state") ---------- */

#define LINKS_STATE_MAGIC "TRSLINKS"
#define LINKS_STATE_FORMAT 1u
/** Bump when the compile set or the header parse reads the same bytes
 *  differently: a saved state from before is then rebuilt, not trusted. */
#define LINKS_STATE_SCHEMA "torirs-links-state 2026-12-13b"
/** The packers' racy margin (docs/PACK_REVCONFIG.md, "What unchanged means"). */
#define LINKS_RACY_NS 2000000000LL
/** An mtime no file has: a racy file's, saved so the next build reads it. */
#define LINKS_MTIME_SMUDGED INT64_MIN

static int64_t
links_wall_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static uint64_t
links_fnv(
    uint64_t h,
    const void* data,
    size_t length)
{
    const unsigned char* p = data;
    for( size_t i = 0; i < length; i++ )
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static uint64_t
links_fnv_str(
    uint64_t h,
    const char* text)
{
    return links_fnv(h, text, strlen(text) + 1);
}

/** What the state answers with, as one number: the set and every header
 *  (not the stats): two states with one digest answer every lookup alike. */
static uint64_t
links_state_digest(const struct ToriRSMapEdLinksState* state)
{
    const struct ToriRSMapEdCompileSet* set = &state->set;
    uint64_t h = 1469598103934665603ull;
    h = links_fnv_str(h, set->world);
    h = links_fnv_str(h, set->rev);
    h = links_fnv(h, &set->labelled, sizeof(set->labelled));
    for( int i = 0; i < set->config_root_count; i++ )
        h = links_fnv_str(h, set->config_roots[i]);
    h = links_fnv(h, "|", 1);
    for( int i = 0; i < set->spawn_root_count; i++ )
        h = links_fnv_str(h, set->spawn_roots[i]);
    h = links_fnv(h, "|", 1);
    for( int i = 0; i < set->arrow_count; i++ )
    {
        h = links_fnv_str(h, set->arrows[i].official);
        h = links_fnv_str(h, set->arrows[i].copy);
        h = links_fnv_str(h, set->arrows[i].hash);
    }
    h = links_fnv(h, "|", 1);
    for( int i = 0; i < set->spawn_count; i++ )
        h = links_fnv_str(h, set->spawns[i]);
    h = links_fnv(h, "|", 1);
    for( int i = 0; i < set->file_count; i++ )
        h = links_fnv_str(h, set->files[i]);
    for( int i = 0; i < state->index.count; i++ )
    {
        const struct ToriRSMapEdTriggerHeader* hd = &state->index.headers[i];
        h = links_fnv_str(h, hd->trigger);
        h = links_fnv_str(h, hd->subject);
        h = links_fnv(h, &hd->file, sizeof(hd->file));
        h = links_fnv(h, &hd->line, sizeof(hd->line));
    }
    for( int i = 0; i < state->spawn_row_count; i++ )
    {
        const struct ToriRSMapEdLinksSpawnRow* row = &state->spawn_rows[i];
        int const facts[6] = { row->is_obj, row->x, row->z, row->level, row->file, row->line };
        h = links_fnv_str(h, row->name);
        h = links_fnv(h, facts, sizeof(facts));
    }
    return h;
}

void
ToriRSMapEd_LinksStateFree(struct ToriRSMapEdLinksState* state)
{
    if( !state )
        return;
    ToriRSMapEd_TriggerIndexFree(&state->index);
    ToriRSMapEd_CompileSetFree(&state->set);
    free(state->files);
    free(state->spawn_rows);
    free(state->spawn_files);
    memset(state, 0, sizeof(*state));
}

/** The cached file `rel` of `cache` (its headers usable when its size and
 *  mtime are unchanged), or -1. */
static int
links_cache_find(
    const struct ToriRSMapEdLinksState* cache,
    const char* rel)
{
    char* const* found;
    if( !cache || cache->set.file_count == 0 || !cache->files )
        return -1;
    found = bsearch(&rel, cache->set.files, (size_t)cache->set.file_count, sizeof(*cache->set.files), links_cmp);
    return found ? (int)(found - cache->set.files) : -1;
}

static void
links_spawn_row_add(
    struct ToriRSMapEdLinksState* state,
    const char* name,
    int is_obj,
    int x,
    int z,
    int level,
    int file,
    int line)
{
    struct ToriRSMapEdLinksSpawnRow* row;
    if( state->spawn_row_count == state->spawn_row_cap )
    {
        int const cap = state->spawn_row_cap ? state->spawn_row_cap * 2 : 4096;
        state->spawn_rows = realloc(state->spawn_rows, (size_t)cap * sizeof(*state->spawn_rows));
        assert(state->spawn_rows);
        state->spawn_row_cap = cap;
    }
    row = &state->spawn_rows[state->spawn_row_count++];
    snprintf(row->name, sizeof(row->name), "%s", name);
    row->is_obj = is_obj;
    row->x = x;
    row->z = z;
    row->level = level;
    row->file = file;
    row->line = line;
}

/** A spawn file's rows, as links_spawn_scan reads them. */
static void
links_spawn_text(
    struct ToriRSMapEdLinksState* state,
    char* text,
    int file)
{
    int is_obj = 0;
    int line = 1;
    for( char* at = text; at && *at; line++ )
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
        else if( at[0] != '/' && sscanf(at, "%95s %d %d %d", name, &x, &z, &level) == 4 )
            links_spawn_row_add(state, name, is_obj, x, z, level, file, line);
        at = next;
    }
}

int
ToriRSMapEd_LinksStateBuild(
    const char* content_dir,
    const char* world,
    const struct ToriRSMapEdLinksState* cache,
    struct ToriRSMapEdLinksState* out,
    char* why,
    size_t why_size)
{
    assert(content_dir);
    assert(world);
    assert(out);
    assert(why);
    memset(out, 0, sizeof(*out));
    if( !ToriRSMapEd_CompileSetLoad(content_dir, world, &out->set, why, why_size) )
        return 0;
    out->files = calloc((size_t)out->set.file_count + 1, sizeof(*out->files));
    assert(out->files);
    for( int f = 0; f < out->set.file_count; f++ )
    {
        struct ToriRSMapEdLinksFile* file = &out->files[f];
        char path[1400];
        int is_dir = 0;
        int c;

        snprintf(path, sizeof(path), "%s/%s", content_dir, out->set.files[f]);
        file->header_first = out->index.count;
        file->stamp_ns = links_wall_ns();
        if( !TRDir_Stat(path, &file->size, &file->mtime_ns, &is_dir) || is_dir )
        {
            file->size = -1;
            file->mtime_ns = -1;
            continue;
        }
        /* Unchanged by size and full-resolution mtime (inequality only; a
         * racy file was saved smudged and never compares equal): its
         * headers are the cache's. */
        c = links_cache_find(cache, out->set.files[f]);
        if( c >= 0 && cache->files[c].size == file->size && cache->files[c].mtime_ns == file->mtime_ns )
        {
            const struct ToriRSMapEdLinksFile* old = &cache->files[c];
            for( int h = 0; h < old->header_count; h++ )
            {
                const struct ToriRSMapEdTriggerHeader* hd = &cache->index.headers[old->header_first + h];
                index_add(&out->index, hd->trigger, strlen(hd->trigger), hd->subject, strlen(hd->subject), f,
                    hd->line);
            }
            file->stamp_ns = old->stamp_ns;
        }
        else
        {
            char* text = links_read(content_dir, out->set.files[f], NULL);
            out->reread++;
            if( text )
            {
                index_text(&out->index, text, f);
                free(text);
            }
        }
        file->header_count = out->index.count - file->header_first;
    }
    /* The spawn rows the same way: a spawn file unchanged keeps its rows. */
    out->spawn_files = calloc((size_t)out->set.spawn_count + 1, sizeof(*out->spawn_files));
    assert(out->spawn_files);
    for( int f = 0; f < out->set.spawn_count; f++ )
    {
        struct ToriRSMapEdLinksFile* file = &out->spawn_files[f];
        char path[1400];
        int is_dir = 0;
        char* const* found = NULL;
        const char* rel = out->set.spawns[f];

        snprintf(path, sizeof(path), "%s/%s", content_dir, rel);
        file->header_first = out->spawn_row_count;
        file->stamp_ns = links_wall_ns();
        if( !TRDir_Stat(path, &file->size, &file->mtime_ns, &is_dir) || is_dir )
        {
            file->size = -1;
            file->mtime_ns = -1;
            continue;
        }
        if( cache && cache->spawn_files && cache->set.spawn_count > 0 )
            found = bsearch(&rel, cache->set.spawns, (size_t)cache->set.spawn_count, sizeof(*cache->set.spawns),
                links_cmp);
        if( found && cache->spawn_files[found - cache->set.spawns].size == file->size
            && cache->spawn_files[found - cache->set.spawns].mtime_ns == file->mtime_ns )
        {
            const struct ToriRSMapEdLinksFile* old = &cache->spawn_files[found - cache->set.spawns];
            for( int r = 0; r < old->header_count; r++ )
            {
                const struct ToriRSMapEdLinksSpawnRow* row = &cache->spawn_rows[old->header_first + r];
                links_spawn_row_add(out, row->name, row->is_obj, row->x, row->z, row->level, f, row->line);
            }
            file->stamp_ns = old->stamp_ns;
        }
        else
        {
            char* text = links_read(content_dir, rel, NULL);
            out->reread++;
            if( text )
            {
                links_spawn_text(out, text, f);
                free(text);
            }
        }
        file->header_count = out->spawn_row_count - file->header_first;
    }
    out->digest = links_state_digest(out);
    return 1;
}

int
ToriRSMapEd_LinksSpawnsIndexed(
    const struct ToriRSMapEdLinksState* state,
    const char* type,
    const char* name,
    int x,
    int z,
    int level,
    struct ToriRSMapEdLink* out,
    int max)
{
    int const is_obj = strcmp(type, "obj") == 0;
    int count = 0;
    int first_pass;

    assert(state);
    assert(type);
    assert(name);
    assert(out || max == 0);
    /* As LinksSpawns: the rows on the tile first, then the rest. */
    for( int pass = x >= 0 ? 0 : 1; pass < 2; pass++ )
    {
        first_pass = pass == 1 ? count : 0;
        for( int i = 0; i < state->spawn_row_count && count < max; i++ )
        {
            const struct ToriRSMapEdLinksSpawnRow* row = &state->spawn_rows[i];
            int const tile = row->x == x && row->z == z && row->level == level;
            struct ToriRSMapEdLink* link;
            if( row->is_obj != is_obj || strcmp(row->name, name) != 0 )
                continue;
            if( pass == 0 && !tile )
                continue;
            if( pass == 1 && x >= 0 && tile )
                continue; /* listed first already */
            link = &out[count++];
            memset(link, 0, sizeof(*link));
            snprintf(link->header, sizeof(link->header), "spawn %s %s %d %d %d", row->is_obj ? "obj" : "npc",
                row->name, row->x, row->z, row->level);
            snprintf(link->subject, sizeof(link->subject), "%s", row->name);
            snprintf(link->rel, sizeof(link->rel), "%s", state->set.spawns[row->file]);
            link->line = row->line;
            link->tier = TORIRSMAPED_LINK_MENTION;
            link->origin = ToriRSMapEd_LinkOrigin(&state->set, link->rel);
            links_origin_note(&state->set, link->rel, link->note, sizeof(link->note));
        }
        (void)first_pass;
    }
    return count;
}

/* -- the file: a header, then a body of u32-length strings and fixed ints -- */

struct links_out
{
    unsigned char* data;
    size_t size;
    size_t cap;
};

static void
links_out_add(
    struct links_out* out,
    const void* bytes,
    size_t length)
{
    if( out->size + length > out->cap )
    {
        size_t cap = out->cap ? out->cap : 65536;
        while( cap < out->size + length )
            cap *= 2;
        out->data = realloc(out->data, cap);
        assert(out->data);
        out->cap = cap;
    }
    memcpy(out->data + out->size, bytes, length);
    out->size += length;
}

static void
links_out_u32(
    struct links_out* out,
    uint32_t value)
{
    links_out_add(out, &value, 4);
}

static void
links_out_i64(
    struct links_out* out,
    int64_t value)
{
    links_out_add(out, &value, 8);
}

static void
links_out_str(
    struct links_out* out,
    const char* text)
{
    uint32_t const n = (uint32_t)strlen(text);
    links_out_u32(out, n);
    links_out_add(out, text, n);
}

struct links_in
{
    const unsigned char* data;
    size_t size;
    size_t at;
    int bad;
};

static uint32_t
links_in_u32(struct links_in* in)
{
    uint32_t value = 0;
    if( in->bad || in->size - in->at < 4 )
    {
        in->bad = 1;
        return 0;
    }
    memcpy(&value, in->data + in->at, 4);
    in->at += 4;
    return value;
}

static int64_t
links_in_i64(struct links_in* in)
{
    int64_t value = 0;
    if( in->bad || in->size - in->at < 8 )
    {
        in->bad = 1;
        return 0;
    }
    memcpy(&value, in->data + in->at, 8);
    in->at += 8;
    return value;
}

/** A string into `out` (`cap` bytes); a longer one marks the input bad. */
static void
links_in_str(
    struct links_in* in,
    char* out,
    size_t cap)
{
    uint32_t const n = links_in_u32(in);
    out[0] = '\0';
    if( in->bad || n >= cap || in->size - in->at < n )
    {
        in->bad = 1;
        return;
    }
    memcpy(out, in->data + in->at, n);
    out[n] = '\0';
    in->at += n;
}

static uint64_t
links_state_schema(void)
{
    uint32_t const sizes[] = { (uint32_t)sizeof(struct ToriRSMapEdTriggerHeader),
        (uint32_t)sizeof(struct ToriRSMapEdArrow), TORIRSMAPED_LINKS_PATH_MAX, TORIRSMAPED_LINKS_NAME_MAX,
        TORIRSMAPED_LINKS_ROOTS_MAX };
    uint64_t h = links_fnv_str(1469598103934665603ull, LINKS_STATE_SCHEMA);
    const char* salt = getenv("TORIRS_CATALOG_SCHEMA_SALT");
    h = links_fnv(h, sizes, sizeof(sizes));
    if( salt && salt[0] )
        h = links_fnv_str(h, salt);
    return h;
}

struct links_header
{
    char magic[8];
    uint32_t format;
    uint32_t pad;
    uint64_t schema;
    uint64_t body_size;
    uint64_t body_sum;
};

int
ToriRSMapEd_LinksStateSave(
    const struct ToriRSMapEdLinksState* state,
    const char* content_dir,
    const char* path,
    char* why,
    size_t why_size)
{
    struct links_out body = { NULL, 0, 0 };
    struct links_header header;
    char temp[1500];
    FILE* file;
    int ok;
    const struct ToriRSMapEdCompileSet* set;

    assert(state);
    assert(content_dir);
    assert(path);
    assert(why);
    set = &state->set;
    links_out_str(&body, content_dir);
    links_out_str(&body, set->world);
    links_out_str(&body, set->rev);
    links_out_u32(&body, (uint32_t)set->labelled);
    links_out_u32(&body, (uint32_t)set->config_root_count);
    for( int i = 0; i < set->config_root_count; i++ )
        links_out_str(&body, set->config_roots[i]);
    links_out_u32(&body, (uint32_t)set->spawn_root_count);
    for( int i = 0; i < set->spawn_root_count; i++ )
        links_out_str(&body, set->spawn_roots[i]);
    links_out_u32(&body, (uint32_t)set->arrow_count);
    for( int i = 0; i < set->arrow_count; i++ )
    {
        links_out_str(&body, set->arrows[i].official);
        links_out_str(&body, set->arrows[i].copy);
        links_out_str(&body, set->arrows[i].hash);
    }
    links_out_u32(&body, (uint32_t)set->spawn_count);
    for( int i = 0; i < set->spawn_count; i++ )
    {
        const struct ToriRSMapEdLinksFile* file = &state->spawn_files[i];
        links_out_str(&body, set->spawns[i]);
        links_out_i64(&body, file->size);
        links_out_i64(&body,
            file->mtime_ns + LINKS_RACY_NS >= file->stamp_ns ? LINKS_MTIME_SMUDGED : file->mtime_ns);
        links_out_i64(&body, file->stamp_ns);
        links_out_u32(&body, (uint32_t)file->header_count);
        for( int r = 0; r < file->header_count; r++ )
        {
            const struct ToriRSMapEdLinksSpawnRow* row = &state->spawn_rows[file->header_first + r];
            links_out_str(&body, row->name);
            links_out_u32(&body, (uint32_t)row->is_obj);
            links_out_u32(&body, (uint32_t)row->x);
            links_out_u32(&body, (uint32_t)row->z);
            links_out_u32(&body, (uint32_t)row->level);
            links_out_u32(&body, (uint32_t)row->line);
        }
    }
    links_out_u32(&body, (uint32_t)set->file_count);
    for( int f = 0; f < set->file_count; f++ )
    {
        const struct ToriRSMapEdLinksFile* file = &state->files[f];
        links_out_str(&body, set->files[f]);
        links_out_i64(&body, file->size);
        /* The racy rule: an mtime not 2 s older than the moment it was taken
         * may hide a same-size rewrite in its own tick: smudged, so the next
         * build reads the file. */
        links_out_i64(&body,
            file->mtime_ns + LINKS_RACY_NS >= file->stamp_ns ? LINKS_MTIME_SMUDGED : file->mtime_ns);
        links_out_i64(&body, file->stamp_ns);
        links_out_u32(&body, (uint32_t)file->header_count);
        for( int h = 0; h < file->header_count; h++ )
        {
            const struct ToriRSMapEdTriggerHeader* hd = &state->index.headers[file->header_first + h];
            links_out_str(&body, hd->trigger);
            links_out_str(&body, hd->subject);
            links_out_u32(&body, (uint32_t)hd->line);
        }
    }
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, LINKS_STATE_MAGIC, 8);
    header.format = LINKS_STATE_FORMAT;
    header.schema = links_state_schema();
    header.body_size = body.size;
    header.body_sum = links_fnv(1469598103934665603ull, body.data, body.size);
    /* A temporary file renamed over the old one: a reader sees one or the
     * other, never a part. */
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    file = fopen(temp, "wb");
    if( !file )
    {
        snprintf(why, why_size, "cannot write %s", temp);
        free(body.data);
        return 0;
    }
    ok = fwrite(&header, 1, sizeof(header), file) == sizeof(header);
    ok &= body.size == 0 || fwrite(body.data, 1, body.size, file) == body.size;
    ok &= fclose(file) == 0;
    free(body.data);
    if( !ok )
    {
        snprintf(why, why_size, "short write to %s", temp);
        (void)remove(temp);
        return 0;
    }
#if defined(_WIN32)
    ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    ok = rename(temp, path) == 0;
#endif
    if( !ok )
    {
        snprintf(why, why_size, "cannot rename %s over %s", temp, path);
        (void)remove(temp);
        return 0;
    }
    return 1;
}

int
ToriRSMapEd_LinksStateLoad(
    const char* path,
    const char* content_dir,
    const char* world,
    struct ToriRSMapEdLinksState* out,
    char* why,
    size_t why_size)
{
    struct links_header header;
    struct links_in in;
    unsigned char* data;
    size_t size = 0;
    char text[TORIRSMAPED_LINKS_PATH_MAX * 8];
    struct ToriRSMapEdCompileSet* set;
    uint32_t n;

    assert(path);
    assert(content_dir);
    assert(world);
    assert(out);
    assert(why);
    memset(out, 0, sizeof(*out));
    {
        FILE* file = fopen(path, "rb");
        long length;
        if( !file )
        {
            snprintf(why, why_size, "no saved links at %s", path);
            return 0;
        }
        fseek(file, 0, SEEK_END);
        length = ftell(file);
        fseek(file, 0, SEEK_SET);
        data = malloc(length > 0 ? (size_t)length : 1);
        assert(data);
        size = length > 0 ? fread(data, 1, (size_t)length, file) : 0;
        fclose(file);
    }
#define LINKS_REJECT(...)                                                                                            \
    do                                                                                                               \
    {                                                                                                                \
        snprintf(why, why_size, __VA_ARGS__);                                                                        \
        free(data);                                                                                                  \
        ToriRSMapEd_LinksStateFree(out);                                                                             \
        return 0;                                                                                                    \
    } while( 0 )
    if( size < sizeof(header) )
        LINKS_REJECT("truncated (%zu bytes)", size);
    memcpy(&header, data, sizeof(header));
    if( memcmp(header.magic, LINKS_STATE_MAGIC, 8) != 0 )
        LINKS_REJECT("not a saved links state");
    if( header.format != LINKS_STATE_FORMAT )
        LINKS_REJECT("format %u, this server writes %u", header.format, LINKS_STATE_FORMAT);
    if( header.schema != links_state_schema() )
        LINKS_REJECT("written by a server with another links schema");
    if( header.body_size != size - sizeof(header) )
        LINKS_REJECT("%zu body bytes where its header says %llu (truncated or grown)", size - sizeof(header),
            (unsigned long long)header.body_size);
    if( links_fnv(1469598103934665603ull, data + sizeof(header), (size_t)header.body_size) != header.body_sum )
        LINKS_REJECT("its checksum fails");
    in.data = data + sizeof(header);
    in.size = (size_t)header.body_size;
    in.at = 0;
    in.bad = 0;
    set = &out->set;
    links_in_str(&in, text, sizeof(text));
    if( in.bad || strcmp(text, content_dir) != 0 )
        LINKS_REJECT("written for the content tree %s", text);
    links_in_str(&in, set->world, sizeof(set->world));
    if( in.bad || strcmp(set->world, world) != 0 )
        LINKS_REJECT("written for the world '%s' (now '%s')", set->world, world);
    links_in_str(&in, set->rev, sizeof(set->rev));
    set->labelled = (int)links_in_u32(&in);
    n = links_in_u32(&in);
    if( n > TORIRSMAPED_LINKS_ROOTS_MAX )
        LINKS_REJECT("damaged (record roots)");
    for( uint32_t i = 0; i < n; i++ )
        links_in_str(&in, set->config_roots[i], sizeof(set->config_roots[i]));
    set->config_root_count = (int)n;
    n = links_in_u32(&in);
    if( n > TORIRSMAPED_LINKS_ROOTS_MAX )
        LINKS_REJECT("damaged (spawn roots)");
    for( uint32_t i = 0; i < n; i++ )
        links_in_str(&in, set->spawn_roots[i], sizeof(set->spawn_roots[i]));
    set->spawn_root_count = (int)n;
    n = links_in_u32(&in);
    if( in.bad || n > in.size / 12 )
        LINKS_REJECT("damaged (arrows)");
    set->arrows = calloc((size_t)n + 1, sizeof(*set->arrows));
    assert(set->arrows);
    set->arrow_count = (int)n;
    for( uint32_t i = 0; i < n; i++ )
    {
        links_in_str(&in, set->arrows[i].official, sizeof(set->arrows[i].official));
        links_in_str(&in, set->arrows[i].copy, sizeof(set->arrows[i].copy));
        links_in_str(&in, set->arrows[i].hash, sizeof(set->arrows[i].hash));
    }
    n = links_in_u32(&in);
    if( in.bad || n > in.size / 4 )
        LINKS_REJECT("damaged (spawns)");
    set->spawns = calloc((size_t)n + 1, sizeof(*set->spawns));
    out->spawn_files = calloc((size_t)n + 1, sizeof(*out->spawn_files));
    assert(set->spawns);
    assert(out->spawn_files);
    for( uint32_t i = 0; i < n && !in.bad; i++ )
    {
        struct ToriRSMapEdLinksFile* file = &out->spawn_files[i];
        uint32_t rows;
        links_in_str(&in, text, TORIRSMAPED_LINKS_PATH_MAX);
        set->spawns[set->spawn_count++] = links_strdup(text);
        if( i > 0 && strcmp(set->spawns[i - 1], set->spawns[i]) >= 0 )
            LINKS_REJECT("damaged (spawn files out of order)");
        file->size = links_in_i64(&in);
        file->mtime_ns = links_in_i64(&in);
        file->stamp_ns = links_in_i64(&in);
        file->header_first = out->spawn_row_count;
        rows = links_in_u32(&in);
        if( in.bad || rows > in.size / 24 )
            LINKS_REJECT("damaged (spawn rows)");
        for( uint32_t r = 0; r < rows && !in.bad; r++ )
        {
            char name[TORIRSMAPED_LINKS_NAME_MAX];
            int facts[5];
            links_in_str(&in, name, sizeof(name));
            for( int k = 0; k < 5; k++ )
                facts[k] = (int)links_in_u32(&in);
            if( !in.bad )
                links_spawn_row_add(out, name, facts[0], facts[1], facts[2], facts[3], (int)i, facts[4]);
        }
        file->header_count = out->spawn_row_count - file->header_first;
    }
    n = links_in_u32(&in);
    if( in.bad || n > in.size / 4 )
        LINKS_REJECT("damaged (files)");
    set->files = calloc((size_t)n + 1, sizeof(*set->files));
    out->files = calloc((size_t)n + 1, sizeof(*out->files));
    assert(set->files);
    assert(out->files);
    for( uint32_t f = 0; f < n && !in.bad; f++ )
    {
        struct ToriRSMapEdLinksFile* file = &out->files[f];
        uint32_t headers;
        links_in_str(&in, text, TORIRSMAPED_LINKS_PATH_MAX);
        set->files[set->file_count++] = links_strdup(text);
        if( f > 0 && strcmp(set->files[f - 1], set->files[f]) >= 0 )
            LINKS_REJECT("damaged (files out of order)");
        file->size = links_in_i64(&in);
        file->mtime_ns = links_in_i64(&in);
        file->stamp_ns = links_in_i64(&in);
        file->header_first = out->index.count;
        headers = links_in_u32(&in);
        if( in.bad || headers > in.size / 12 )
            LINKS_REJECT("damaged (headers)");
        for( uint32_t h = 0; h < headers && !in.bad; h++ )
        {
            char trigger[32];
            char subject[TORIRSMAPED_LINKS_NAME_MAX];
            uint32_t line;
            links_in_str(&in, trigger, sizeof(trigger));
            links_in_str(&in, subject, sizeof(subject));
            line = links_in_u32(&in);
            if( !in.bad )
                index_add(&out->index, trigger, strlen(trigger), subject, strlen(subject), (int)f, (int)line);
        }
        file->header_count = out->index.count - file->header_first;
    }
    if( in.bad || in.at != in.size )
        LINKS_REJECT("damaged (its body does not parse whole)");
#undef LINKS_REJECT
    free(data);
    out->digest = links_state_digest(out);
    return 1;
}

char*
ToriRSMapEd_LinksStateDump(const struct ToriRSMapEdLinksState* state)
{
    struct links_out out = { NULL, 0, 0 };
    char line[1200];
    const struct ToriRSMapEdCompileSet* set;

    assert(state);
    set = &state->set;
#define LINKS_LINE(...)                                                                                              \
    do                                                                                                               \
    {                                                                                                                \
        int const n_ = snprintf(line, sizeof(line), __VA_ARGS__);                                                    \
        links_out_add(&out, line, n_ > 0 ? (size_t)(n_ < (int)sizeof(line) ? n_ : (int)sizeof(line) - 1) : 0);       \
    } while( 0 )
    LINKS_LINE("world %s rev %s labelled %d\n", set->world, set->rev, set->labelled);
    for( int i = 0; i < set->config_root_count; i++ )
        LINKS_LINE("configs %s\n", set->config_roots[i]);
    for( int i = 0; i < set->spawn_root_count; i++ )
        LINKS_LINE("spawnroot %s\n", set->spawn_roots[i]);
    for( int i = 0; i < set->arrow_count; i++ )
        LINKS_LINE("arrow %s -> %s %s\n", set->arrows[i].official, set->arrows[i].copy, set->arrows[i].hash);
    for( int i = 0; i < set->spawn_count; i++ )
        LINKS_LINE("spawn %s\n", set->spawns[i]);
    for( int i = 0; i < state->spawn_row_count; i++ )
    {
        const struct ToriRSMapEdLinksSpawnRow* row = &state->spawn_rows[i];
        LINKS_LINE("row %s %s %d %d %d %s:%d\n", row->is_obj ? "obj" : "npc", row->name, row->x, row->z, row->level,
            set->spawns[row->file], row->line);
    }
    for( int i = 0; i < state->index.count; i++ )
    {
        const struct ToriRSMapEdTriggerHeader* hd = &state->index.headers[i];
        LINKS_LINE("[%s,%s] %s:%d\n", hd->trigger, hd->subject, set->files[hd->file], hd->line);
    }
    for( int i = 0; i < set->file_count; i++ )
        LINKS_LINE("file %s\n", set->files[i]);
#undef LINKS_LINE
    links_out_add(&out, "", 1);
    return (char*)out.data;
}

/* ---- config rows from candidates (the catalog's) --------------------------------- */

struct links_cand_row
{
    int rank;
    const char* rel;
    int line;
    int owned;
};

static int
links_cand_row_cmp(
    const void* a,
    const void* b)
{
    const struct links_cand_row* x = a;
    const struct links_cand_row* y = b;
    int c;
    if( x->rank != y->rank )
        return x->rank - y->rank;
    c = strcmp(x->rel, y->rel);
    if( c )
        return c;
    return x->line - y->line;
}

/** 1 when LinksConfig's walk would list `rel`: under a record root, and no
 *  folder between the root and the file holds `.revision`. */
static int
links_config_walked(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* rel)
{
    for( int r = 0; r < set->config_root_count; r++ )
    {
        const char* root = set->config_roots[r];
        size_t n = strlen(root);
        while( n > 0 && root[n - 1] == '/' )
            n--;
        if( !links_under(rel, root) )
            continue;
        for( const char* at = strchr(rel + n + 1, '/'); at; at = strchr(at + 1, '/') )
        {
            char marker[1500];
            snprintf(marker, sizeof(marker), "%s/%.*s/.revision", content_dir, (int)(at - rel), rel);
            if( links_is_file(marker) )
                return 0;
        }
        return 1;
    }
    return 0;
}

int
ToriRSMapEd_LinksConfigFrom(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    const char* const* rels,
    const int* lines,
    int n,
    struct ToriRSMapEdLink* out,
    int max)
{
    struct links_cand_row* rows;
    char ext[40];
    char cache[200];
    char world_configs[200];
    int kept = 0;
    int count = 0;

    assert(content_dir);
    assert(set);
    assert(type);
    assert(name);
    assert(out || max == 0);
    assert(rels || n == 0);
    assert(lines || n == 0);
    snprintf(ext, sizeof(ext), ".%s", type);
    snprintf(cache, sizeof(cache), "configs/%s/all.%s", set->rev, type);
    rows = calloc((size_t)n + 1, sizeof(*rows));
    assert(rows);
    snprintf(world_configs, sizeof(world_configs), "configs/%s", set->world);
    for( int i = 0; i < n; i++ )
    {
        if( !links_ends_with(rels[i], ext) && strcmp(rels[i], cache) != 0 )
            continue;
        /* The world's own folder is read below, whatever world the catalog
         * indexed. */
        if( links_under(rels[i], world_configs) && strcmp(rels[i], cache) != 0 )
            continue;
        if( strcmp(rels[i], cache) != 0 && !links_config_walked(content_dir, set, rels[i]) )
            continue;
        rows[kept].rank = strcmp(rels[i], cache) == 0 ? 4 : links_config_rank(set, type, rels[i]);
        rows[kept].rel = rels[i];
        rows[kept].line = lines[i];
        rows[kept].owned = 0;
        kept++;
    }
    /* The revision folder's other record files (examine.<type>: the catalog
     * indexes only its all.<type>) and the world's own folder (the catalog's
     * world may be another): few, small files, read. */
    {
        struct ToriRSMapEdLink* scanned = calloc(64, sizeof(*scanned));
        int scanned_count = 0;
        const char* folders[2] = { set->rev, set->world };
        assert(scanned);
        for( int k = 0; k < (strcmp(set->rev, set->world) == 0 ? 1 : 2); k++ )
        {
            char dir[1400];
            struct TRDirList list;
            struct TRDirEntry entry;
            snprintf(dir, sizeof(dir), "%s/configs/%s", content_dir, folders[k]);
            if( !TRDir_Open(&list, dir) )
                continue;
            while( TRDir_Next(&list, &entry) )
            {
                char rel[400];
                if( entry.name[0] == '.' || !links_ends_with(entry.name, ext) )
                    continue;
                snprintf(rel, sizeof(rel), "configs/%s/%s", folders[k], entry.name);
                if( strcmp(rel, cache) == 0 || !links_config_walked(content_dir, set, rel) )
                    continue;
                scanned_count = links_config_scan(content_dir, set, rel, name, links_config_rank(set, type, rel),
                    scanned, scanned_count, 64);
            }
            TRDir_Close(&list);
        }
        rows = realloc(rows, (size_t)(kept + scanned_count + 1) * sizeof(*rows));
        assert(rows);
        for( int i = 0; i < scanned_count; i++ )
        {
            rows[kept].rank = scanned[i].config_rank;
            rows[kept].rel = links_strdup(scanned[i].rel);
            rows[kept].line = scanned[i].line;
            rows[kept].owned = 1;
            kept++;
        }
        free(scanned);
    }
    qsort(rows, (size_t)kept, sizeof(*rows), links_cand_row_cmp);
    for( int i = 0; i < kept && count < max; i++ )
        links_config_row(set, rows[i].rel, name, rows[i].rank, rows[i].line, &out[count++]);
    for( int i = 0; i < kept; i++ )
        if( rows[i].owned )
            free((char*)rows[i].rel);
    free(rows);
    return count;
}

/* ---- an edit taken in without a walk ---------------------------------------------- */

int
ToriRSMapEd_LinksStateUpdateFiles(
    const char* content_dir,
    struct ToriRSMapEdLinksState* state,
    const char* const* rels,
    int n)
{
    struct ToriRSMapEdTriggerIndex index;
    struct ToriRSMapEdLinksState spawns;
    int changed_files = 0;
    int changed_spawns = 0;
    unsigned char* stale_file;
    unsigned char* stale_spawn;

    assert(content_dir);
    assert(state);
    assert(rels || n == 0);
    stale_file = calloc((size_t)state->set.file_count + 1, 1);
    stale_spawn = calloc((size_t)state->set.spawn_count + 1, 1);
    assert(stale_file);
    assert(stale_spawn);
    for( int i = 0; i < n; i++ )
    {
        const char* rel = rels[i];
        char path[1400];
        int64_t size;
        int64_t mtime;
        int is_dir = 0;
        char* const* found;
        if( links_ends_with(rel, "/scripts.sources") || strstr(rel, "pack_revconfig_") )
            goto walk;
        if( !links_ends_with(rel, ".rs2") && !links_ends_with(rel, ".spawn") )
            continue;
        snprintf(path, sizeof(path), "%s/%s", content_dir, rel);
        if( !TRDir_Stat(path, &size, &mtime, &is_dir) || is_dir )
            goto walk; /* gone: the set changes */
        if( links_ends_with(rel, ".rs2") )
        {
            found = state->set.file_count > 0 ? bsearch(&rel, state->set.files, (size_t)state->set.file_count,
                                                    sizeof(*state->set.files), links_cmp)
                                              : NULL;
            if( !found )
                goto walk; /* a new script: is it compiled? the walk says */
            if( state->files[found - state->set.files].size != size
                || state->files[found - state->set.files].mtime_ns != mtime )
            {
                stale_file[found - state->set.files] = 1;
                changed_files = 1;
            }
        }
        else
        {
            found = state->set.spawn_count > 0 ? bsearch(&rel, state->set.spawns, (size_t)state->set.spawn_count,
                                                     sizeof(*state->set.spawns), links_cmp)
                                               : NULL;
            if( !found )
                goto walk;
            if( state->spawn_files[found - state->set.spawns].size != size
                || state->spawn_files[found - state->set.spawns].mtime_ns != mtime )
            {
                stale_spawn[found - state->set.spawns] = 1;
                changed_spawns = 1;
            }
        }
    }
    if( changed_files )
    {
        memset(&index, 0, sizeof(index));
        for( int f = 0; f < state->set.file_count; f++ )
        {
            struct ToriRSMapEdLinksFile* file = &state->files[f];
            int const first = index.count;
            if( stale_file[f] )
            {
                char path[1400];
                int is_dir = 0;
                char* text = links_read(content_dir, state->set.files[f], NULL);
                snprintf(path, sizeof(path), "%s/%s", content_dir, state->set.files[f]);
                file->stamp_ns = links_wall_ns();
                if( !TRDir_Stat(path, &file->size, &file->mtime_ns, &is_dir) )
                {
                    file->size = -1;
                    file->mtime_ns = -1;
                }
                state->reread++;
                if( text )
                {
                    index_text(&index, text, f);
                    free(text);
                }
            }
            else
                for( int h = 0; h < file->header_count; h++ )
                {
                    const struct ToriRSMapEdTriggerHeader* hd = &state->index.headers[file->header_first + h];
                    index_add(&index, hd->trigger, strlen(hd->trigger), hd->subject, strlen(hd->subject), f, hd->line);
                }
            file->header_first = first;
            file->header_count = index.count - first;
        }
        ToriRSMapEd_TriggerIndexFree(&state->index);
        state->index = index;
    }
    if( changed_spawns )
    {
        memset(&spawns, 0, sizeof(spawns));
        for( int f = 0; f < state->set.spawn_count; f++ )
        {
            struct ToriRSMapEdLinksFile* file = &state->spawn_files[f];
            int const first = spawns.spawn_row_count;
            if( stale_spawn[f] )
            {
                char path[1400];
                int is_dir = 0;
                char* text = links_read(content_dir, state->set.spawns[f], NULL);
                snprintf(path, sizeof(path), "%s/%s", content_dir, state->set.spawns[f]);
                file->stamp_ns = links_wall_ns();
                if( !TRDir_Stat(path, &file->size, &file->mtime_ns, &is_dir) )
                {
                    file->size = -1;
                    file->mtime_ns = -1;
                }
                state->reread++;
                if( text )
                {
                    links_spawn_text(&spawns, text, f);
                    free(text);
                }
            }
            else
                for( int r = 0; r < file->header_count; r++ )
                {
                    const struct ToriRSMapEdLinksSpawnRow* row = &state->spawn_rows[file->header_first + r];
                    links_spawn_row_add(&spawns, row->name, row->is_obj, row->x, row->z, row->level, f, row->line);
                }
            file->header_first = first;
            file->header_count = spawns.spawn_row_count - first;
        }
        free(state->spawn_rows);
        state->spawn_rows = spawns.spawn_rows;
        state->spawn_row_count = spawns.spawn_row_count;
        state->spawn_row_cap = spawns.spawn_row_cap;
    }
    free(stale_file);
    free(stale_spawn);
    if( changed_files || changed_spawns )
    {
        uint64_t const digest = links_state_digest(state);
        int const moved = digest != state->digest;
        state->digest = digest;
        return moved;
    }
    return 0;
walk:
    free(stale_file);
    free(stale_spawn);
    return -1;
}
