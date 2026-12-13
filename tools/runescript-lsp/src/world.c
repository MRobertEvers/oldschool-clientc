/* stat and S_ISDIR are POSIX, which -std=c11 hides unless asked for. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "world.h"

#include "index.h"
#include "platform.h"
#include "util.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32) && !defined(S_ISDIR)
#define S_ISDIR(mode) (((mode) & _S_IFMT) == _S_IFDIR)
#endif

/* ------------------------------------------------------------------ */
/* Paths                                                               */
/* ------------------------------------------------------------------ */

char*
RS_PathKey(const char* path)
{
    char* key;
    char* p;

    assert(path);
    key = Str_Dup(path);
    for( p = key; *p; p++ )
    {
        if( *p == '\\' )
            *p = '/';
#if defined(_WIN32)
        /* NTFS compares names without case, and VS Code spells a drive
         * letter in lower case where the walk spells it as it was given. */
        *p = (char)tolower((unsigned char)*p);
#endif
    }
    return key;
}

static int
path_is_file(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && !S_ISDIR(info.st_mode);
}

static int
path_is_dir(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static long long
path_stamp(const char* path)
{
    struct stat info;

    if( stat(path, &info) != 0 )
        return -1;
    /* Size as well as the second: an edit that lands in the same second as
     * the load (a test, a script) still differs in length more often than not. */
    return (long long)info.st_mtime * 1000003LL + (long long)info.st_size;
}

/**
 * Fold `x/../` and `./` in place. A group line names its tables relative to
 * the pack folder (`../../configs/osrs243/all.npc.compack`); left unfolded,
 * that spelling reaches the editor as a second path for the same file.
 */
static void
path_fold(char* path)
{
    char* read = path;
    char* write = path;

    while( *read )
    {
        if( (read == path || read[-1] == '/') && read[0] == '.' && read[1] == '/' )
        {
            read += 2;
            continue;
        }
        if( (read == path || read[-1] == '/') && read[0] == '.' && read[1] == '.' &&
            (read[2] == '/' || read[2] == '\0') && write > path )
        {
            /* Back over the previous segment, unless it is itself `..`. */
            char* segment = write - 1;

            while( segment > path && segment[-1] != '/' )
                segment--;
            if( !(segment[0] == '.' && segment[1] == '.' && segment[2] == '/') )
            {
                write = segment;
                read += read[2] ? 3 : 2;
                continue;
            }
        }
        *write++ = *read++;
    }
    *write = '\0';
}

/** `<a>/<b>`, malloc'd, `/`-separated where this joined them, folded. */
static char*
path_join(const char* a, const char* b)
{
    struct Buf out = { 0 };
    size_t length = strlen(a);

    Buf_AppendStr(&out, a);
    if( length && a[length - 1] != '/' && a[length - 1] != '\\' )
        Buf_AppendChar(&out, '/');
    Buf_AppendStr(&out, b);
    path_fold(out.data);
    return out.data;
}

/* ------------------------------------------------------------------ */
/* A set of paths                                                      */
/* ------------------------------------------------------------------ */

static unsigned
key_hash(const char* key)
{
    unsigned hash = 2166136261u;

    for( ; *key; key++ )
        hash = (hash ^ (unsigned char)*key) * 16777619u;
    return hash;
}

static void
pathset_insert_key(struct RS_PathSet* set, char* key);

static void
pathset_grow(struct RS_PathSet* set)
{
    char** old = set->keys;
    int old_capacity = set->capacity;
    int i;

    set->capacity = set->capacity ? set->capacity * 2 : 1024;
    set->keys = (char**)calloc((size_t)set->capacity, sizeof(*set->keys));
    assert(set->keys);
    set->count = 0;
    for( i = 0; i < old_capacity; i++ )
    {
        if( old[i] )
            pathset_insert_key(set, old[i]);
    }
    free(old);
}

static void
pathset_insert_key(struct RS_PathSet* set, char* key)
{
    unsigned slot;

    if( (set->count + 1) * 2 > set->capacity )
        pathset_grow(set);
    slot = key_hash(key) & (unsigned)(set->capacity - 1);
    while( set->keys[slot] )
        slot = (slot + 1) & (unsigned)(set->capacity - 1);
    set->keys[slot] = key;
    set->count++;
}

static int
pathset_has_key(const struct RS_PathSet* set, const char* key)
{
    unsigned slot;

    if( !set->capacity )
        return 0;
    slot = key_hash(key) & (unsigned)(set->capacity - 1);
    while( set->keys[slot] )
    {
        if( strcmp(set->keys[slot], key) == 0 )
            return 1;
        slot = (slot + 1) & (unsigned)(set->capacity - 1);
    }
    return 0;
}

static void
pathset_free(struct RS_PathSet* set)
{
    int i;

    for( i = 0; i < set->capacity; i++ )
        free(set->keys[i]);
    free(set->keys);
    memset(set, 0, sizeof(*set));
}

/* ------------------------------------------------------------------ */
/* The tree                                                            */
/* ------------------------------------------------------------------ */

int
RS_WorldFindContentRoot(const char* folder, char* out, size_t out_size)
{
    static const char* const k_below[] = { "", "osrs-content", "OSRS-Content/osrs-content", NULL };
    int i;

    assert(folder);
    assert(out);
    for( i = 0; k_below[i]; i++ )
    {
        char* candidate = *k_below[i] ? path_join(folder, k_below[i]) : Str_Dup(folder);
        char* meta = path_join(candidate, "meta.ini");
        int found = path_is_file(meta);

        free(meta);
        if( found )
        {
            char* p;

            snprintf(out, out_size, "%s", candidate);
            for( p = out; *p; p++ )
            {
                if( *p == '\\' )
                    *p = '/';
            }
            /* A trailing separator would double up in every joined path. */
            while( strlen(out) > 1 && out[strlen(out) - 1] == '/' )
                out[strlen(out) - 1] = '\0';
            free(candidate);
            return 1;
        }
        free(candidate);
    }
    return 0;
}

/** Trim blanks and a line end in place; returns the first non-blank. */
static char*
trim(char* text)
{
    size_t length;

    while( *text == ' ' || *text == '\t' )
        text++;
    length = strlen(text);
    while( length && (text[length - 1] == '\n' || text[length - 1] == '\r' ||
                      text[length - 1] == ' ' || text[length - 1] == '\t') )
        text[--length] = '\0';
    return text;
}

static int
is_comment(const char* line)
{
    return line[0] == ';' || line[0] == '#' || (line[0] == '/' && line[1] == '/');
}

/** `key = value` in `[section]` of an ini file, malloc'd, or NULL. */
static char*
ini_value(const char* path, const char* section, const char* key)
{
    FILE* f = fopen(path, "r");
    char line[4096];
    int in_section = 0;
    size_t key_length = strlen(key);

    if( !f )
        return NULL;
    while( fgets(line, sizeof(line), f) )
    {
        char* p = trim(line);

        if( *p == '[' )
        {
            char* end = strchr(p, ']');

            in_section = end && (size_t)(end - p - 1) == strlen(section) &&
                         strncmp(p + 1, section, strlen(section)) == 0;
            continue;
        }
        if( !in_section || strncmp(p, key, key_length) != 0 )
            continue;
        p += key_length;
        while( *p == ' ' || *p == '\t' )
            p++;
        if( *p != '=' )
            continue;
        fclose(f);
        return Str_Dup(trim(p + 1));
    }
    fclose(f);
    return NULL;
}

char*
RS_WorldTreeRevision(const char* content_root)
{
    char* meta = path_join(content_root, "meta.ini");
    char* value = ini_value(meta, "cache", "rev_name");

    free(meta);
    if( value && !*value )
    {
        free(value);
        return NULL;
    }
    return value;
}

int
RS_WorldExists(const char* content_root, const char* name)
{
    char path[2048];

    assert(content_root);
    assert(name);
    if( !*name || strchr(name, '/') || strchr(name, '\\') || strcmp(name, "..") == 0 )
        return 0;
    snprintf(path, sizeof(path), "%s/pack/%s/scripts.sources", content_root, name);
    return path_is_file(path);
}

struct ListContext
{
    const char* content_root;
    char** names;
    int count;
};

static void
list_world(void* context, const char* path, int is_directory)
{
    struct ListContext* list = (struct ListContext*)context;
    const char* name = Str_Basename(path);

    if( !is_directory || !RS_WorldExists(list->content_root, name) )
        return;
    list->names = (char**)realloc(list->names, (size_t)(list->count + 1) * sizeof(*list->names));
    assert(list->names);
    list->names[list->count++] = Str_Dup(name);
}

static int
compare_names(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

int
RS_WorldList(const char* content_root, char*** out)
{
    struct ListContext list = { content_root, NULL, 0 };
    char* pack = path_join(content_root, "pack");

    assert(out);
    Plat_ListDirectory(pack, &list, list_world);
    free(pack);
    if( list.count )
        qsort(list.names, (size_t)list.count, sizeof(*list.names), compare_names);
    *out = list.names;
    return list.count;
}

/* ------------------------------------------------------------------ */
/* Building the set                                                    */
/* ------------------------------------------------------------------ */

enum FileRole
{
    ROLE_SCRIPT,
    ROLE_RECORD,
    ROLE_TABLE
};

static void
world_add(struct RS_World* world, const char* path, enum FileRole role)
{
    char* key = RS_PathKey(path);

    if( pathset_has_key(&world->members, key) )
    {
        free(key);
        return;
    }
    pathset_insert_key(&world->members, key);
    if( world->file_count == world->file_capacity )
    {
        world->file_capacity = world->file_capacity ? world->file_capacity * 2 : 4096;
        world->files =
            (char**)realloc(world->files, (size_t)world->file_capacity * sizeof(*world->files));
        assert(world->files);
    }
    world->files[world->file_count++] = Str_Dup(path);
    if( role == ROLE_SCRIPT )
        world->script_count++;
    else if( role == ROLE_RECORD )
        world->record_count++;
    else
        world->table_count++;
}

static void
world_watch(struct RS_World* world, const char* path)
{
    world->control = (char**)realloc(world->control,
                                     (size_t)(world->control_count + 1) * sizeof(*world->control));
    assert(world->control);
    world->control_stamp = (long long*)realloc(
        world->control_stamp, (size_t)(world->control_count + 1) * sizeof(*world->control_stamp));
    assert(world->control_stamp);
    world->control[world->control_count] = Str_Dup(path);
    world->control_stamp[world->control_count] = path_stamp(path);
    world->control_count++;
}

/** What a folder walk keeps: scripts, record blocks, or spawn rows. */
enum WalkKind
{
    WALK_SCRIPTS,
    WALK_RECORDS,
    WALK_SPAWNS
};

struct Walk
{
    struct RS_World* world;
    enum WalkKind kind;
    /** The other roots of the same list: each is walked once, as its own. */
    char** roots;
    int root_count;
    const char* this_root;
};

static int
is_revision_dir(const char* path)
{
    char* marker = path_join(path, ".revision");
    int marked = path_is_file(marker);

    free(marker);
    return marked;
}

static int
is_world_replaced(const struct RS_World* world, const char* path)
{
    return RS_WorldReplacementFor(world, path) != NULL;
}

static int
is_other_root(const struct Walk* walk, const char* path)
{
    char* key = RS_PathKey(path);
    int i;
    int found = 0;

    for( i = 0; i < walk->root_count && !found; i++ )
    {
        char* root = RS_PathKey(walk->roots[i]);

        if( walk->roots[i] != walk->this_root && strcmp(root, key) == 0 )
            found = 1;
        free(root);
    }
    free(key);
    return found;
}

static void
walk_entry(void* context, const char* path, int is_directory)
{
    struct Walk* walk = (struct Walk*)context;
    const char* name = Str_Basename(path);
    const char* extension;

    if( name[0] == '.' )
        return;
    if( is_directory )
    {
        /* sscompile's rule (ssc_build.c walk_sources): a folder that holds
         * `.revision` is another revision's or another world's, compiled
         * only when a line names it; and a folder another line names is
         * that line's, walked once. */
        if( is_revision_dir(path) || is_other_root(walk, path) )
            return;
        Plat_ListDirectory(path, walk, walk_entry);
        return;
    }

    extension = Str_Extension(path);
    if( walk->kind == WALK_SCRIPTS )
    {
        if( strcmp(extension, "rs2") == 0 )
        {
            if( !is_world_replaced(walk->world, path) )
                world_add(walk->world, path, ROLE_SCRIPT);
        }
        else if( strcmp(extension, "constant") == 0 )
        {
            world_add(walk->world, path, ROLE_SCRIPT);
        }
        return;
    }
    if( walk->kind == WALK_SPAWNS )
    {
        if( strcmp(extension, "spawn") == 0 )
            world_add(walk->world, path, ROLE_RECORD);
        return;
    }
    /* Record blocks only: a name table counts when the pack names it, not
     * because it sits in a records folder (configs/torirs/npc.names is
     * torirs's table, which torirs_extras restates in its own). */
    if( RS_IsConfigExtension(extension) && strcmp(extension, "names") != 0 &&
        strcmp(extension, "pack") != 0 && strcmp(extension, "compack") != 0 &&
        strcmp(extension, "constant") != 0 && strcmp(extension, "spawn") != 0 )
        world_add(walk->world, path, ROLE_RECORD);
}

static void
walk_roots(struct RS_World* world, enum WalkKind kind, char** roots, int root_count)
{
    struct Walk walk;
    int i;

    memset(&walk, 0, sizeof(walk));
    walk.world = world;
    walk.kind = kind;
    walk.roots = roots;
    walk.root_count = root_count;
    for( i = 0; i < root_count; i++ )
    {
        if( !path_is_dir(roots[i]) )
        {
            fprintf(stderr, "runescript-lsp: world %s names %s, which is not a folder\n",
                    world->name, roots[i]);
            continue;
        }
        walk.this_root = roots[i];
        Plat_ListDirectory(roots[i], &walk, walk_entry);
    }
}

static void
free_list(char** items, int count)
{
    int i;

    for( i = 0; i < count; i++ )
        free(items[i]);
    free(items);
}

/** Split a blank-separated value into content-root-relative folders. */
static int
split_roots(const char* content_root, const char* value, char*** out)
{
    char** roots = NULL;
    int count = 0;
    const char* p = value;

    while( p && *p )
    {
        const char* end;
        char* relative;

        while( *p == ' ' || *p == '\t' )
            p++;
        end = p;
        while( *end && *end != ' ' && *end != '\t' )
            end++;
        if( end == p )
            break;
        relative = Str_DupN(p, (size_t)(end - p));
        roots = (char**)realloc(roots, (size_t)(count + 1) * sizeof(*roots));
        assert(roots);
        roots[count++] = path_join(content_root, relative);
        free(relative);
        p = end;
    }
    *out = roots;
    return count;
}

/** scripts.sources, as ssc_main.c reads `--sources`. */
static void
load_sources(struct RS_World* world, const char* sources)
{
    FILE* f = fopen(sources, "r");
    char line[2048];
    char** roots = NULL;
    int root_count = 0;
    char** files = NULL;
    int file_count = 0;
    int i;

    if( !f )
        return;
    while( fgets(line, sizeof(line), f) )
    {
        char* p = trim(line);
        size_t n = strlen(p);
        char* arrow;

        if( n == 0 || is_comment(p) )
            continue;
        arrow = strstr(p, " -> ");
        if( arrow )
        {
            char* official_end = arrow;
            char* copy = trim(arrow + 4);
            char* official;

            while( official_end > p && (official_end[-1] == ' ' || official_end[-1] == '\t') )
                official_end--;
            *official_end = '\0';
            official = path_join(world->content_root, p);
            /* sscompile refuses a list whose arrow names a missing file; a
             * language server says so and keeps the rest. */
            if( !path_is_file(official) )
                fprintf(stderr, "runescript-lsp: %s: `%s -> %s`: %s does not exist\n", sources, p,
                        copy, p);
            world->arrow_official = (char**)realloc(
                world->arrow_official,
                (size_t)(world->arrow_count + 1) * sizeof(*world->arrow_official));
            assert(world->arrow_official);
            world->arrow_copy = (char**)realloc(
                world->arrow_copy, (size_t)(world->arrow_count + 1) * sizeof(*world->arrow_copy));
            assert(world->arrow_copy);
            world->arrow_official[world->arrow_count] = official;
            world->arrow_copy[world->arrow_count] = path_join(world->content_root, copy);
            world->arrow_count++;
            continue;
        }
        if( p[n - 1] == '/' )
        {
            p[n - 1] = '\0';
            roots = (char**)realloc(roots, (size_t)(root_count + 1) * sizeof(*roots));
            assert(roots);
            roots[root_count++] = path_join(world->content_root, p);
            continue;
        }
        files = (char**)realloc(files, (size_t)(file_count + 1) * sizeof(*files));
        assert(files);
        files[file_count++] = path_join(world->content_root, p);
    }
    fclose(f);

    /* The list's own files first, in its order, then each folder's walk. */
    for( i = 0; i < file_count; i++ )
    {
        if( path_is_file(files[i]) )
            world_add(world, files[i], ROLE_SCRIPT);
        else
            fprintf(stderr, "runescript-lsp: %s names %s, which does not exist\n", sources,
                    files[i]);
    }
    walk_roots(world, WALK_SCRIPTS, roots, root_count);

    /* A copy outside every folder line is compiled by nothing in sscompile's
     * reading, which refuses it; here it still stands in for the official. */
    for( i = 0; i < world->arrow_count; i++ )
    {
        if( path_is_file(world->arrow_copy[i]) )
            world_add(world, world->arrow_copy[i], ROLE_SCRIPT);
    }

    free_list(roots, root_count);
    free_list(files, file_count);
}

/**
 * A config group file's tables: `5 = inv @ ../../configs/osrs243/all.inv.compack
 * tables/inv.server.names`, paths relative to the pack folder, `except(...)`
 * words skipped.
 */
static void
load_group_tables(struct RS_World* world, const char* pack_dir, const char* file)
{
    char* path = path_join(pack_dir, file);
    FILE* f = fopen(path, "r");
    char line[8192];

    if( !f )
    {
        free(path);
        return;
    }
    world_watch(world, path);
    while( fgets(line, sizeof(line), f) )
    {
        char* p = trim(line);
        char* at;

        if( !*p || is_comment(p) )
            continue;
        at = strchr(p, '@');
        if( !at )
            continue;
        p = at + 1;
        for( ;; )
        {
            char* end;
            char* word;

            while( *p == ' ' || *p == '\t' )
                p++;
            if( !*p )
                break;
            end = p;
            while( *end && *end != ' ' && *end != '\t' )
                end++;
            word = Str_DupN(p, (size_t)(end - p));
            if( strncmp(word, "except(", 7) != 0 )
            {
                char* table = path_join(pack_dir, word);

                if( path_is_file(table) )
                    world_add(world, table, ROLE_TABLE);
                free(table);
            }
            free(word);
            p = end;
        }
    }
    fclose(f);
    free(path);
}

/**
 * The files an asset pack's lines pack: `774 = toa_partydetails
 * file("osrs243/toa_partydetails")` is interfaces/osrs243/toa_partydetails.if
 * and its .compack; a clientscripts line is scripts/<file>.cs2.
 */
static void
load_asset_files(
    struct RS_World* world,
    const char* pack_path,
    const char* kind_dir,
    const char* const* extensions)
{
    FILE* f = fopen(pack_path, "r");
    char line[4096];

    if( !f )
        return;
    while( fgets(line, sizeof(line), f) )
    {
        char* start = strstr(line, "file(\"");
        char* end;
        int i;

        if( !start )
            continue;
        start += 6;
        end = strchr(start, '"');
        if( !end )
            continue;
        *end = '\0';
        for( i = 0; extensions[i]; i++ )
        {
            char relative[1024];
            char* path;

            snprintf(relative, sizeof(relative), "%s/%s.%s", kind_dir, start, extensions[i]);
            path = path_join(world->content_root, relative);
            if( path_is_file(path) )
                world_add(world, path, ROLE_RECORD);
            free(path);
        }
    }
    fclose(f);
}

struct TableDirContext
{
    struct RS_World* world;
    /** The world's own pack folder, when listing the revision's. */
    const char* own_pack;
};

/** `3_interfaces.pack`, `12_clientscripts.groups`: a cache index's own lines. */
static int
is_archive_index(const char* name)
{
    if( !isdigit((unsigned char)name[0]) )
        return 0;
    while( isdigit((unsigned char)*name) )
        name++;
    return *name == '_';
}

static void
table_dir_entry(void* context, const char* path, int is_directory)
{
    struct TableDirContext* tables = (struct TableDirContext*)context;
    const char* extension = Str_Extension(path);
    const char* name = Str_Basename(path);

    if( is_directory )
        return;
    if( strcmp(extension, "names") != 0 && strcmp(extension, "pack") != 0 &&
        strcmp(extension, "compack") != 0 )
        return;
    if( tables->own_pack )
    {
        /* The revision's folder, read because sscompile reads it for every
         * world on the revision (`--pack pack/<rev>`): its category and stat
         * tables and its name tables. Its archive indexes are the revision's
         * own world's; this world states its own, and reading both would put
         * every interface and model in the index twice. */
        char* own;

        if( is_archive_index(name) )
            return;
        own = path_join(tables->own_pack, name);
        if( path_is_file(own) )
        {
            free(own);
            return;
        }
        free(own);
    }
    world_add(tables->world, path, ROLE_TABLE);
}

void
RS_WorldLoad(struct RS_World* world, const char* content_root, const char* name)
{
    char pack_dir[2048];
    char path[2304];
    char* configs;
    char* spawns;
    char** roots = NULL;
    int root_count;
    struct TableDirContext tables;
    static const char* const k_interface_files[] = { "if", "compack", NULL };
    static const char* const k_clientscript_files[] = { "cs2", NULL };

    assert(world);
    assert(content_root);
    assert(name);
    assert(RS_WorldExists(content_root, name));

    memset(world, 0, sizeof(*world));
    world->name = Str_Dup(name);
    world->content_root = Str_Dup(content_root);
    world->revision = RS_WorldTreeRevision(content_root);

    snprintf(pack_dir, sizeof(pack_dir), "%s/pack/%s", content_root, name);

    /* Scripts and constants. */
    snprintf(path, sizeof(path), "%s/scripts.sources", pack_dir);
    world_watch(world, path);
    load_sources(world, path);

    /* Records and spawns, from the pack revconfig's `[sources]`. */
    snprintf(path, sizeof(path), "%s/pack_revconfig_%s.ini", pack_dir, name);
    world_watch(world, path);
    world->pack_rev = ini_value(path, "sources", "rev");
    configs = ini_value(path, "sources", "configs");
    spawns = ini_value(path, "sources", "spawns");
    if( configs )
    {
        root_count = split_roots(content_root, configs, &roots);
        walk_roots(world, WALK_RECORDS, roots, root_count);
        free_list(roots, root_count);
    }
    if( spawns )
    {
        root_count = split_roots(content_root, spawns, &roots);
        walk_roots(world, WALK_SPAWNS, roots, root_count);
        free_list(roots, root_count);
    }
    free(configs);
    free(spawns);

    /* Name tables: what the config groups name, the world's own tables and
     * indexes, then the revision's that sscompile reads besides. */
    load_group_tables(world, pack_dir, "2_configs.client.pack");
    load_group_tables(world, pack_dir, "2_configs.server.pack");
    memset(&tables, 0, sizeof(tables));
    tables.world = world;
    snprintf(path, sizeof(path), "%s/tables", pack_dir);
    Plat_ListDirectory(path, &tables, table_dir_entry);
    Plat_ListDirectory(pack_dir, &tables, table_dir_entry);
    {
        const char* rev = world->pack_rev ? world->pack_rev : world->revision;

        if( rev && strcmp(rev, name) != 0 )
        {
            char rev_dir[2048];

            snprintf(rev_dir, sizeof(rev_dir), "%s/pack/%s", content_root, rev);
            tables.own_pack = pack_dir;
            Plat_ListDirectory(rev_dir, &tables, table_dir_entry);
        }
    }

    /* The interfaces and client scripts the world's asset packs name. */
    snprintf(path, sizeof(path), "%s/3_interfaces.pack", pack_dir);
    world_watch(world, path);
    load_asset_files(world, path, "interfaces", k_interface_files);
    snprintf(path, sizeof(path), "%s/12_clientscripts.pack", pack_dir);
    world_watch(world, path);
    load_asset_files(world, path, "scripts", k_clientscript_files);
}

void
RS_WorldFree(struct RS_World* world)
{
    if( !world )
        return;
    free(world->name);
    free(world->content_root);
    free(world->revision);
    free(world->pack_rev);
    free_list(world->files, world->file_count);
    pathset_free(&world->members);
    free_list(world->arrow_official, world->arrow_count);
    free_list(world->arrow_copy, world->arrow_count);
    free_list(world->control, world->control_count);
    free(world->control_stamp);
    memset(world, 0, sizeof(*world));
}

int
RS_WorldContains(const struct RS_World* world, const char* path)
{
    char* key;
    int found;

    assert(world);
    assert(path);
    key = RS_PathKey(path);
    found = pathset_has_key(&world->members, key);
    free(key);
    return found;
}

const char*
RS_WorldReplacementFor(const struct RS_World* world, const char* path)
{
    char* key;
    const char* copy = NULL;
    int i;

    assert(world);
    assert(path);
    key = RS_PathKey(path);
    for( i = 0; i < world->arrow_count && !copy; i++ )
    {
        char* official = RS_PathKey(world->arrow_official[i]);

        if( strcmp(official, key) == 0 )
            copy = world->arrow_copy[i];
        free(official);
    }
    free(key);
    return copy;
}

int
RS_WorldIsControlFile(const struct RS_World* world, const char* path)
{
    char* key;
    int found = 0;
    int i;

    assert(world);
    assert(path);
    key = RS_PathKey(path);
    for( i = 0; i < world->control_count && !found; i++ )
    {
        char* control = RS_PathKey(world->control[i]);

        found = strcmp(control, key) == 0;
        free(control);
    }
    /* A table the groups name, or a new one under the world's tables/. */
    if( !found && pathset_has_key(&world->members, key) && strstr(key, "/pack/") )
        found = 1;
    free(key);
    return found;
}

int
RS_WorldControlChanged(const struct RS_World* world)
{
    int i;

    assert(world);
    for( i = 0; i < world->control_count; i++ )
    {
        if( path_stamp(world->control[i]) != world->control_stamp[i] )
            return 1;
    }
    return 0;
}

const char*
RS_WorldRelative(const struct RS_World* world, const char* path)
{
    char* root;
    char* key;
    size_t length;
    const char* relative = path;

    assert(world);
    assert(path);
    root = RS_PathKey(world->content_root);
    key = RS_PathKey(path);
    length = strlen(root);
    if( strncmp(key, root, length) == 0 && key[length] == '/' )
        relative = path + length + 1;
    free(root);
    free(key);
    return relative;
}
