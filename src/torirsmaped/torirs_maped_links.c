/*
 * Editor links: what a world compiles, and the triggers, config entries,
 * spawn rows and new-trigger targets found through it. torirs_maped_links.h
 * has the contract.
 */

#include "torirsmaped/torirs_maped_links.h"
#include "torirsmaped/torirs_maped_dirlist.h"
#include "editor/editor_records.h"
#include "editor/editor_worldfile.h"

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
links_list_free(struct LinksList* list)
{
    for( int i = 0; i < list->count; i++ )
        free(list->items[i]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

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

static int
links_list_has(
    char* const* items,
    int count,
    const char* text)
{
    return count > 0 && bsearch(&text, items, (size_t)count, sizeof(*items), links_cmp) != NULL;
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

/** The scripts every other revconfig's list names (pack/<other>/
 *  script.packsources, every folder of pack/ but `world`'s): the revision's
 *  into `rev_files`, the other worlds' into `world_files`, each sorted. What
 *  decides whether a world may write a script in place: the lists alone. */
static void
links_other_lists(
    const char* content_dir,
    const char* world,
    const char* rev,
    struct LinksList* rev_files,
    struct LinksList* world_files)
{
    char path[1400];
    DIR* dir;
    struct dirent* entry;

    snprintf(path, sizeof(path), "%s/pack", content_dir);
    dir = opendir(path);
    while( dir && (entry = readdir(dir)) != NULL )
    {
        char rel[400];
        char* text;
        struct LinksList* into;

        if( entry->d_name[0] == '.' || strcmp(entry->d_name, world) == 0 )
            continue;
        snprintf(rel, sizeof(rel), "pack/%s/script.packsources", entry->d_name);
        text = links_read(content_dir, rel, NULL);
        if( !text )
            continue;
        into = strcmp(entry->d_name, rev) == 0 ? rev_files : world_files;
        for( char* at = text; at && *at; )
        {
            char* next = strchr(at, '\n');
            char* line;

            if( next )
                *next++ = '\0';
            line = links_trim(at);
            at = next;
            if( links_ends_with(line, ".rs2") && line[0] != ';' && line[0] != '#' && line[0] != '/' )
                links_list_add(into, line);
        }
        free(text);
    }
    if( dir )
        closedir(dir);
    links_list_sort(rev_files);
    links_list_sort(world_files);
}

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
    char pending_of[TORIRSMAPED_LINKS_PATH_MAX] = "";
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

    /* The lists name every file (the owner's ruling "Revconfigs spell out
     * EVERY FILE ALWAYS"). A listed file that is a world's version of another
     * -- torirs_extras names torirs's versions too -- is told by the version
     * note above its line (editor_worldfile.h), and only by it: the arrow
     * goes from the file the note names to the line's file. */
    for( int list = 0; list < 2; list++ )
    {
        int line_number = 0;

        snprintf(rel, sizeof(rel), "pack/%s/%s", world, list == 0 ? "script.packsources" : "spawn.packsources");
        text = list == 0 && sources_text ? links_strdup(sources_text) : links_read(content_dir, rel, NULL);
        if( !text )
        {
            snprintf(why, why_size, "world %s has no %s", world, rel);
            links_list_free(&files);
            links_list_free(&spawns);
            free(out->arrows);
            out->arrows = NULL;
            out->arrow_count = 0;
            return 0;
        }
        for( char* at = text; at && *at; )
        {
            char* next = strchr(at, '\n');
            char* line;
            size_t n;

            if( next )
                *next++ = '\0';
            line = links_trim(at);
            at = next;
            line_number++;
            n = strlen(line);
            if( n == 0 )
                continue;
            if( line[0] == ';' || line[0] == '#' || (line[0] == '/' && line[1] == '/') )
            {
                if( !Editor_WorldFileNoteParse(line, n, pending_of, sizeof(pending_of), pending_hash, sizeof(pending_hash)) )
                {
                    pending_of[0] = '\0';
                    pending_hash[0] = '\0';
                }
                continue;
            }
            if( strstr(line, " -> ") || line[n - 1] == '/' )
            {
                snprintf(why, why_size,
                    "%s:%d: \"%s\" %s; a world's lists name every file it builds (run "
                    "tools/revconfig_lists.py convert)",
                    rel, line_number, line, line[n - 1] == '/' ? "names a folder" : "swaps one file for another");
                free(text);
                links_list_free(&files);
                links_list_free(&spawns);
                free(out->arrows);
                out->arrows = NULL;
                out->arrow_count = 0;
                return 0;
            }
            if( list == 1 )
            {
                if( links_ends_with(line, ".spawn") )
                    links_list_add(&spawns, line);
                pending_of[0] = '\0';
                pending_hash[0] = '\0';
                continue;
            }
            if( !links_ends_with(line, ".rs2") )
            {
                pending_of[0] = '\0';
                pending_hash[0] = '\0';
                continue;
            }
            links_list_add(&files, line);
            {
                if( pending_of[0] )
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
                    snprintf(a->official, sizeof(a->official), "%s", pending_of);
                    snprintf(a->copy, sizeof(a->copy), "%s", line);
                    snprintf(a->hash, sizeof(a->hash), "%s", pending_hash);
                }
            }
            pending_of[0] = '\0';
            pending_hash[0] = '\0';
        }
        free(text);
    }
    links_list_sort(&files);
    out->files = files.items;
    out->file_count = files.count;
    links_list_sort(&spawns);
    out->spawns = spawns.items;
    out->spawn_count = spawns.count;
    {
        struct LinksList rev_files = { 0 };
        struct LinksList world_files = { 0 };

        links_other_lists(content_dir, world, out->rev, &rev_files, &world_files);
        out->rev_files = rev_files.items;
        out->rev_file_count = rev_files.count;
        out->other_files = world_files.items;
        out->other_file_count = world_files.count;
    }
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
    for( int i = 0; i < set->rev_file_count; i++ )
        free(set->rev_files[i]);
    for( int i = 0; i < set->other_file_count; i++ )
        free(set->other_files[i]);
    free(set->files);
    free(set->spawns);
    free(set->arrows);
    free(set->rev_files);
    free(set->other_files);
    memset(set, 0, sizeof(*set));
}

int
ToriRSMapEd_CompileSetShared(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel)
{
    assert(set);
    assert(rel);
    return (links_list_has(set->rev_files, set->rev_file_count, rel) ? 1 : 0)
           | (links_list_has(set->other_files, set->other_file_count, rel) ? 2 : 0);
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
    static const char* const names[] = { "own", "official", "inherited" };
    assert((int)origin >= 0);
    assert((int)origin <= TORIRSMAPED_LINK_INHERITED);
    return names[origin];
}

enum ToriRSMapEdLinkOrigin
ToriRSMapEd_LinkOrigin(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel)
{
    int shared;

    assert(set);
    assert(rel);
    /* Who else builds the file, from the lists alone (never its folder): on
     * a labelled revision every file is its own; on a world the revision's
     * list naming it makes it official, another world's list inherited, and
     * no other list naming it the world's own. */
    if( set->labelled )
        return TORIRSMAPED_LINK_OWN;
    shared = ToriRSMapEd_CompileSetShared(set, rel);
    if( shared & 1 )
        return TORIRSMAPED_LINK_OFFICIAL;
    if( shared & 2 )
        return TORIRSMAPED_LINK_INHERITED;
    return TORIRSMAPED_LINK_OWN;
}

/** The arrow whose world-side file is `rel` (the line under a version note),
 *  or NULL. */
static const struct ToriRSMapEdArrow*
links_arrow_to(
    const struct ToriRSMapEdCompileSet* set,
    const char* rel)
{
    for( int i = 0; i < set->arrow_count; i++ )
        if( strcmp(set->arrows[i].copy, rel) == 0 )
            return &set->arrows[i];
    return NULL;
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
    const struct ToriRSMapEdArrow* arrow = links_arrow_to(set, rel);

    /* The arrow (the version note) is provenance, said and never used. */
    if( origin == TORIRSMAPED_LINK_OWN && arrow )
        snprintf(out, out_size, "%s's own: its version of %s", set->world, arrow->official);
    else if( origin == TORIRSMAPED_LINK_OWN )
        snprintf(out, out_size, "%s's own", set->world);
    else if( origin == TORIRSMAPED_LINK_OFFICIAL )
        snprintf(out, out_size, "official %s: every world on it compiles it unless its list names its own file",
            set->rev);
    else if( arrow )
        snprintf(out, out_size, "shared: another world's list names it too (a version of %s); an edit gives %s a file "
                                "of its own", arrow->official, set->world);
    else
        snprintf(out, out_size, "shared: another world's list names it too; an edit gives %s a file of its own",
            set->world);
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
    /* Who else builds the file is the lookup's (`rank`, from the lists). */
    row->origin = rank == 3 ? TORIRSMAPED_LINK_INHERITED
                  : rank == 4 && !set->labelled ? TORIRSMAPED_LINK_OFFICIAL
                                                : TORIRSMAPED_LINK_OWN;
    row->config_rank = rank;
    if( rank == 1 )
        snprintf(row->note, sizeof(row->note), "%s's own record", set->world);
    else if( rank == 2 )
        snprintf(row->note, sizeof(row->note), "%s's own server-only record", set->world);
    else if( rank == 3 )
        snprintf(row->note, sizeof(row->note),
            "shared: another world's list names this file too; a save gives %s a file of its own", set->world);
    else if( set->labelled )
        snprintf(row->note, sizeof(row->note), "the revision's record: shared by every world on %s", set->rev);
    else
        snprintf(row->note, sizeof(row->note),
            "the revision's record: shared by every world on %s; a save gives %s a file of its own", set->rev,
            set->world);
}

/** A record file's place for `set`'s world (LinksConfig's order), from who
 *  else the lists say builds the file (`kind`, editor_records.h
 *  Editor_RecordsRank, and `shared`, Editor_RecordsShared's bits; never a
 *  folder): 1 the world's own record file, 2 its own server section, 3 a file
 *  another world's list names too, 4 the revision's file. A record is stated
 *  once, so a world shows one place for it. */
static int
links_config_rank(
    const struct ToriRSMapEdCompileSet* set,
    int kind,
    int shared)
{
    if( kind == 0 )
        return 4;
    if( kind == 1 )
        return set->labelled ? 4 : 1;
    if( kind == 2 )
        return 3;
    return !set->labelled && !shared ? 2 : 3;
}

struct links_config_place
{
    int rank;
    struct Editor_RecordsPlace place;
};

static int
links_config_place_cmp(
    const void* a,
    const void* b)
{
    const struct links_config_place* x = a;
    const struct links_config_place* y = b;
    int c;
    if( x->rank != y->rank )
        return x->rank - y->rank;
    c = strcmp(x->place.rel, y->place.rel);
    if( c )
        return c;
    return x->place.line - y->place.line;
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
    struct links_config_place places[64];
    struct Editor_RecordsPlace found[64];
    int const t = Editor_RecordsType(type, strlen(type));
    int n;
    int count = 0;

    assert(content_dir);
    assert(set);
    assert(type);
    assert(name);
    assert(out || max == 0);
    if( t < 0 )
        return 0;
    /* Every file the world's lists name that states the record (the one
     * lookup, editor_records.h): no folder is walked for records. */
    n = Editor_RecordsWhereIn(content_dir, set->world, set->rev, set->labelled ? NULL : set->world, t, name, found, 64);
    for( int i = 0; i < n; i++ )
    {
        places[i].place = found[i];
        places[i].rank = links_config_rank(set, found[i].rank, found[i].shared);
    }
    if( n > 1 )
        qsort(places, (size_t)n, sizeof(*places), links_config_place_cmp);
    for( int i = 0; i < n && count < max; i++ )
        links_config_row(set, places[i].place.rel, name, places[i].rank, places[i].place.line, &out[count++]);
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
        /* Record data in the files the world's lists name (a coord= field).
         * The revision's export and raw dump are Jagex's blocks and hold no
         * map coordinates worth a row. */
        struct LinksList files = { 0 };
        static const char* const k_types[] = { "npc", "loc", "obj", "enum", "struct", "dbrow", "param", "inv" };
        for( size_t e = 0; e < sizeof(k_types) / sizeof(k_types[0]); e++ )
        {
            char** listed = NULL;
            int const n = Editor_RecordsFilesIn(content_dir, set->world, set->rev, set->labelled ? NULL : set->world,
                Editor_RecordsType(k_types[e], strlen(k_types[e])), &listed);
            for( int i = 0; i < n; i++ )
                if( !Editor_RecordsIsExport(listed[i]) && !Editor_RecordsIsDump(listed[i])
                    && strlen(listed[i]) < TORIRSMAPED_LINKS_PATH_MAX )
                    links_list_add(&files, listed[i]);
            Editor_RecordsFilesFree(listed, n);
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
/** The listed record file that states `[name]` of `type`: with `own_only`
 *  the world's own (its tree), else whoever's; "" when none does. */
static void
links_record_file(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* type,
    const char* name,
    int own_only,
    char* out,
    size_t out_size)
{
    struct ToriRSMapEdLink rows[8];
    int const n = ToriRSMapEd_LinksConfig(content_dir, set, type, name, rows, 8);

    out[0] = '\0';
    for( int i = 0; i < n; i++ )
        if( !own_only || rows[i].config_rank == 1 || rows[i].config_rank == 2 )
        {
            snprintf(out, out_size, "%s", rows[i].rel);
            return;
        }
}

/** The folder of a script path Editor_WorldFile made
 *  (<feature path>/scripts/<x>.rs2 -> <feature path>), and its last part. */
static void
links_feature_of(
    const char* script,
    char* folder,
    size_t folder_size,
    char* feature,
    size_t feature_size)
{
    const char* end = strrchr(script, '/');
    const char* start;
    int length;

    folder[0] = '\0';
    feature[0] = '\0';
    if( !end )
        return;
    length = (int)(end - script);
    if( length > 8 && strncmp(end - 8, "/scripts", 8) == 0 )
        length -= 8;
    snprintf(folder, folder_size, "%.*s", length, script);
    start = script + length;
    while( start > script && start[-1] != '/' )
        start--;
    snprintf(feature, feature_size, "%.*s", (int)(script + length - start), start);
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

/* How many of Editor_WorldFileNew's paths Make copy and Add trigger try. */
#define LINKS_COPY_ATTEMPTS 10

/** Rules 2, 3 and 5 name a file to append to: when another revconfig's list
 *  names it too (the lists alone; never its folder), a world writes a file of
 *  its own beside it instead (editor_worldfile.h Editor_WorldFileNew): the
 *  first of its paths that no other list names and that is the world's
 *  listed file (appended to) or free (made). The note says so. */
static void
links_plan_add_own(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    struct ToriRSMapEdAddPlan* out)
{
    char shared_rel[TORIRSMAPED_LINKS_PATH_MAX];
    size_t length;

    if( set->labelled || !out->rel[0] || !ToriRSMapEd_CompileSetShared(set, out->rel) )
        return;
    snprintf(shared_rel, sizeof(shared_rel), "%s", out->rel);
    for( int attempt = 0; attempt < LINKS_COPY_ATTEMPTS; attempt++ )
    {
        char path[1600];

        if( !Editor_WorldFileNew(set->world, shared_rel, attempt, out->rel, sizeof(out->rel)) )
            break;
        if( strcmp(out->rel, shared_rel) == 0 || ToriRSMapEd_CompileSetShared(set, out->rel) )
            continue;
        snprintf(path, sizeof(path), "%s/%s", content_dir, out->rel);
        if( !ToriRSMapEd_CompileSetHas(set, out->rel) && links_is_file(path) )
            continue;
        length = strlen(out->note);
        snprintf(out->note + length, sizeof(out->note) - length,
            " %s is named by another revconfig's list too: %s's own file beside it", shared_rel, set->world);
        return;
    }
    out->rel[0] = '\0';
    out->rule = 0;
    snprintf(out->note, sizeof(out->note), "%s is named by another revconfig's list too, and %s has no free path for a "
                                           "file of its own beside it",
        shared_rel, set->world);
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
        (void)Editor_WorldFile(set->world, EDITOR_WORLDFILE_QUEST, quest, "rs2", out->rel, sizeof(out->rel));
        snprintf(out->header, sizeof(out->header), "[%s,%s]", trigger, quest);
        snprintf(out->note, sizeof(out->note), "the quest's own script.%s", shared);
        links_plan_add_own(content_dir, set, out);
        return out->rule;
    }
    snprintf(out->header, sizeof(out->header), "[%s,%s]", trigger, name);

    /* 1. the entity already has triggers in a file of the world's own: one
     *    no other revconfig's list names (the lists alone, never a folder). */
    for( int i = 0; i < index->count; i++ )
    {
        const struct ToriRSMapEdTriggerHeader* h = &index->headers[i];
        const char* rel = set->files[h->file];
        if( strcmp(h->subject, name) != 0 || ToriRSMapEd_LinkOrigin(set, rel) != TORIRSMAPED_LINK_OWN )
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

    /* 2. the world's own record: the script beside its record file. */
    links_record_file(content_dir, set, type, name, 1, record, sizeof(record));
    if( record[0] && !set->labelled )
    {
        char feat[TORIRSMAPED_LINKS_NAME_MAX];
        char folder[300];
        char siblings[256][TORIRSMAPED_LINKS_NAME_MAX];
        int sibling_count;

        out->rule = 2;
        if( !Editor_WorldFile(set->world, EDITOR_WORLDFILE_BESIDE, record, NULL, out->rel, sizeof(out->rel)) )
            (void)Editor_WorldFile(set->world, EDITOR_WORLDFILE_FEATURE, set->world, NULL, out->rel, sizeof(out->rel));
        links_feature_of(out->rel, folder, sizeof(folder), feat, sizeof(feat));
        sibling_count = links_record_names(content_dir, record, siblings, 256);
        for( int i = 0; i < index->count; i++ )
        {
            const struct ToriRSMapEdTriggerHeader* h = &index->headers[i];
            const char* rel = set->files[h->file];
            int sibling = 0;
            if( !links_under(rel, folder) )
                continue;
            for( int k = 0; k < sibling_count && !sibling; k++ )
                sibling = strcmp(siblings[k], h->subject) == 0;
            if( sibling )
            {
                snprintf(out->rel, sizeof(out->rel), "%s", rel);
                break;
            }
        }
        snprintf(out->note, sizeof(out->note), "%s is %s's own record (%s): its feature %s's scripts", name,
            set->world, record, feat);
        links_plan_add_own(content_dir, set, out);
        return out->rule;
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
                "Make copy gives this world its own file of it instead",
                out->header, set->files[h->file], h->line, set->world);
            return 4;
        }
    }
    {
        char feat[TORIRSMAPED_LINKS_NAME_MAX] = "";
        char folder[300];
        char by_category[200] = "";
        /* The feature named; else the script beside the record's file
         * (whoever's it is, in this world's tree); else the world's own
         * feature of its name. Never a folder looked through. */
        if( feature && feature[0] )
            (void)Editor_WorldFile(set->world, EDITOR_WORLDFILE_FEATURE, feature, NULL, out->rel, sizeof(out->rel));
        else
        {
            links_record_file(content_dir, set, type, name, 0, record, sizeof(record));
            if( !record[0]
                || !Editor_WorldFile(set->world, EDITOR_WORLDFILE_BESIDE, record, NULL, out->rel, sizeof(out->rel)) )
                (void)Editor_WorldFile(set->world, EDITOR_WORLDFILE_FEATURE, set->world, NULL, out->rel, sizeof(out->rel));
        }
        links_feature_of(out->rel, folder, sizeof(folder), feat, sizeof(feat));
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
        snprintf(out->note, sizeof(out->note), "a specific handler in %s's feature %s (feature=<name> picks another).%s%s",
            set->world, feat, by_category, shared);
        links_plan_add_own(content_dir, set, out);
        return out->rule;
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

/** Whether the world's script.packsources as saved on disk (not the
 *  session's) names `rel` on a line of its own. */
static int
links_saved_list_names(
    const char* content_dir,
    const char* world,
    const char* rel)
{
    char list[400];
    char* text;
    int named = 0;

    snprintf(list, sizeof(list), "pack/%s/script.packsources", world);
    text = links_read(content_dir, list, NULL);
    if( !text )
        return 0;
    for( char* at = text; at && *at && !named; )
    {
        char* next = strchr(at, '\n');
        if( next )
            *next++ = '\0';
        named = strcmp(links_trim(at), rel) == 0;
        at = next;
    }
    free(text);
    return named;
}

enum ToriRSMapEdCopyStatus
ToriRSMapEd_LinksPlanCopy(
    const char* content_dir,
    const struct ToriRSMapEdCompileSet* set,
    const char* official_rel,
    struct ToriRSMapEdCopyPlan* out)
{
    char path[1600];

    assert(content_dir);
    assert(set);
    assert(official_rel);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->status = TORIRSMAPED_COPY_REFUSED;
    snprintf(out->official, sizeof(out->official), "%s", official_rel);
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
            "a .spawn is not copied: add the rows to %s's own edited spawn file for the square instead",
            set->world);
        return out->status;
    }
    if( !links_ends_with(official_rel, ".rs2") )
    {
        snprintf(out->why, sizeof(out->why), "only an .rs2 has a world's version made this way (%s is not one)",
            official_rel);
        return out->status;
    }
    if( !ToriRSMapEd_CompileSetHas(set, official_rel) )
    {
        /* Its own file made already: one of the new file's paths
         * (editor_worldfile.h, the one place that says where a world's file
         * goes) that the world compiles in its place. */
        for( int attempt = 0; attempt < LINKS_COPY_ATTEMPTS; attempt++ )
        {
            if( !Editor_WorldFileNew(set->world, official_rel, attempt, out->copy, sizeof(out->copy)) )
                break;
            if( strcmp(out->copy, official_rel) != 0 && ToriRSMapEd_CompileSetHas(set, out->copy)
                && !ToriRSMapEd_CompileSetShared(set, out->copy) )
            {
                out->status = TORIRSMAPED_COPY_ALREADY;
                snprintf(out->why, sizeof(out->why), "%s already compiles its own file %s", set->world, out->copy);
                return out->status;
            }
        }
        out->copy[0] = '\0';
        snprintf(out->why, sizeof(out->why), "%s does not compile %s", set->world, official_rel);
        return out->status;
    }
    /* Only a file another revconfig's list names too is copied (the lists
     * alone say so, never its folder): the world's alone is edited. */
    if( ToriRSMapEd_LinkOrigin(set, official_rel) == TORIRSMAPED_LINK_OWN )
    {
        snprintf(out->why, sizeof(out->why), "%s is %s's own file (no other list names it): edit it", official_rel,
            set->world);
        return out->status;
    }
    /* The world's new file: the first of its paths that is not the file, that
     * no other list names, and that is free -- or there and named by the
     * world's saved list: this world's file from a save the session has since
     * undone, which Make copy makes again. */
    for( int attempt = 0; attempt < LINKS_COPY_ATTEMPTS; attempt++ )
    {
        if( !Editor_WorldFileNew(set->world, official_rel, attempt, out->copy, sizeof(out->copy)) )
            break;
        if( strcmp(out->copy, official_rel) == 0 || ToriRSMapEd_CompileSetShared(set, out->copy) )
            continue;
        snprintf(path, sizeof(path), "%s/%s", content_dir, out->copy);
        if( links_is_file(path) && !links_saved_list_names(content_dir, set->world, out->copy) )
            continue;
        if( !ToriRSMapEd_LinksFileHash(content_dir, official_rel, out->hash) )
        {
            out->copy[0] = '\0';
            snprintf(out->why, sizeof(out->why), "%s cannot be read", official_rel);
            return out->status;
        }
        out->status = TORIRSMAPED_COPY_OK;
        return out->status;
    }
    out->copy[0] = '\0';
    snprintf(out->why, sizeof(out->why), "%s has no free path for a file of its own in place of %s", set->world,
        official_rel);
    return out->status;
}

/* ---- the saved state (torirs_maped_links.h, "The links' saved state") ---------- */

#define LINKS_STATE_MAGIC "TRSLINKS"
#define LINKS_STATE_FORMAT 1u
/** Bump when the compile set or the header parse reads the same bytes
 *  differently: a saved state from before is then rebuilt, not trusted. */
#define LINKS_STATE_SCHEMA "torirs-links-state 2026-12-15-shared"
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
    {
        int const shared = ToriRSMapEd_CompileSetShared(set, set->files[i]);
        h = links_fnv_str(h, set->files[i]);
        h = links_fnv(h, &shared, sizeof(shared));
    }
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
        LINKS_LINE("file %s shared %d\n", set->files[i], ToriRSMapEd_CompileSetShared(set, set->files[i]));
#undef LINKS_LINE
    links_out_add(&out, "", 1);
    return (char*)out.data;
}

/* ---- config rows "from the catalog" ------------------------------------------------- */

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
    /* The catalog's sources and the lookup are the same files now (both are
     * what the lists name): the lookup answers, from its index, without a
     * read. */
    assert(rels || n == 0);
    assert(lines || n == 0);
    (void)rels;
    (void)lines;
    (void)n;
    return ToriRSMapEd_LinksConfig(content_dir, set, type, name, out, max);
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
        if( links_ends_with(rel, "/script.packsources") || links_ends_with(rel, "/spawn.packsources")
            || strstr(rel, "pack_revconfig_") )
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
                continue; /* in no revconfig until its list names it: the list's change brings it */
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
                continue; /* in no revconfig until its list names it */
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
