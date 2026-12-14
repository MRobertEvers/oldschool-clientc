/*
 * Import a chunk: reading a world from its files, and the planner
 * (torirs_maped_import.h). Pure with respect to the server: it reads the
 * content tree and the squares and rows it is handed, and writes nothing.
 * Compiled INTO torirsmaped/torirs_maped.c (with the wire half,
 * torirs_maped_import_wire.c) and alone by the import unit test.
 */

#include "torirsmaped/torirs_maped_import.h"

#include "editor/editor_cmd.h"
#include "editor/editor_spawn.h"
#include "editor/editor_types.h"

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- small helpers ------------------------------------------------------- */

static char*
imp_strdup(const char* text)
{
    size_t const length = strlen(text);
    char* copy = malloc(length + 1);
    assert(copy);
    memcpy(copy, text, length + 1);
    return copy;
}

/** A whole file under `content_dir`, NUL-terminated (malloc'd); NULL when it
 *  cannot be read. */
static char*
imp_read(
    const char* content_dir,
    const char* rel,
    size_t* out_size)
{
    char path[2048];
    FILE* f;
    long size;
    char* data;
    size_t got;

    if( out_size )
        *out_size = 0;
    if( !content_dir[0] || rel[0] == '/' || (rel[0] && rel[1] == ':') )
        snprintf(path, sizeof(path), "%s", rel);
    else
        snprintf(path, sizeof(path), "%s/%s", content_dir, rel);
    f = fopen(path, "rb");
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(f);
        return NULL;
    }
    data = malloc((size_t)size + 1);
    assert(data);
    got = fread(data, 1, (size_t)size, f);
    data[got] = '\0';
    fclose(f);
    if( out_size )
        *out_size = got;
    return data;
}

static uint32_t
imp_fnv(
    uint32_t hash,
    const void* data,
    size_t length)
{
    const unsigned char* at = data;
    for( size_t i = 0; i < length; i++ )
    {
        hash ^= at[i];
        hash *= 16777619u;
    }
    return hash;
}

#define IMP_FNV_SEED 2166136261u

/** "a/b/../c" -> "a/c", in place: pack lines name files relative to the
 *  pack folder ("../../configs/osrs243/all.loc.compack"). */
static void
imp_normalise(char* path)
{
    char* parts[64];
    int count = 0;
    char buf[1024];
    char* save;

    snprintf(buf, sizeof(buf), "%s", path);
    for( char* part = strtok_r(buf, "/", &save); part; part = strtok_r(NULL, "/", &save) )
    {
        if( strcmp(part, ".") == 0 )
            continue;
        if( strcmp(part, "..") == 0 )
        {
            if( count > 0 )
                count--;
            continue;
        }
        if( count < 64 )
            parts[count++] = part;
    }
    path[0] = '\0';
    for( int i = 0; i < count; i++ )
    {
        strcat(path, parts[i]);
        if( i + 1 < count )
            strcat(path, "/");
    }
}

const char*
ToriRSMapEdImport_TypeName(enum ToriRSMapEdImportType type)
{
    static const char* const names[TORIRSMAPED_IMPORT_TYPE_COUNT] = { "loc", "npc", "obj", "underlay", "overlay" };
    assert((int)type >= 0);
    assert((int)type < TORIRSMAPED_IMPORT_TYPE_COUNT);
    return names[type];
}

static int
imp_type_parse(const char* name)
{
    for( int i = 0; i < TORIRSMAPED_IMPORT_TYPE_COUNT; i++ )
        if( strcmp(name, ToriRSMapEdImport_TypeName((enum ToriRSMapEdImportType)i)) == 0 )
            return i;
    return -1;
}

/* ---- name tables ----------------------------------------------------------- */

static void
imp_names_add(
    struct ToriRSMapEdImportNames* names,
    int64_t id,
    const char* name)
{
    if( names->count == names->capacity )
    {
        int const want = names->capacity ? names->capacity * 2 : 1024;
        names->ids = realloc(names->ids, (size_t)want * sizeof(*names->ids));
        names->names = realloc(names->names, (size_t)want * sizeof(*names->names));
        assert(names->ids);
        assert(names->names);
        names->capacity = want;
    }
    names->ids[names->count] = id;
    names->names[names->count] = imp_strdup(name);
    names->count++;
}

static const struct ToriRSMapEdImportNames* g_imp_sort_names;

static int
imp_by_id(
    const void* a,
    const void* b)
{
    int const ia = *(const int*)a;
    int const ib = *(const int*)b;
    int64_t const x = g_imp_sort_names->ids[ia];
    int64_t const y = g_imp_sort_names->ids[ib];
    if( x != y )
        return x < y ? -1 : 1;
    return ia - ib;
}

static int
imp_by_name(
    const void* a,
    const void* b)
{
    int const ia = *(const int*)a;
    int const ib = *(const int*)b;
    int const c = strcmp(g_imp_sort_names->names[ia], g_imp_sort_names->names[ib]);
    return c ? c : ia - ib;
}

/** Sort by id (stable: a name's first line wins) and index by name. */
static void
imp_names_finish(struct ToriRSMapEdImportNames* names)
{
    int* order;
    int64_t* ids;
    char** strs;

    if( names->count == 0 )
        return;
    order = malloc((size_t)names->count * sizeof(int));
    assert(order);
    for( int i = 0; i < names->count; i++ )
        order[i] = i;
    g_imp_sort_names = names;
    qsort(order, (size_t)names->count, sizeof(int), imp_by_id);
    ids = malloc((size_t)names->count * sizeof(*ids));
    strs = malloc((size_t)names->count * sizeof(*strs));
    assert(ids);
    assert(strs);
    for( int i = 0; i < names->count; i++ )
    {
        ids[i] = names->ids[order[i]];
        strs[i] = names->names[order[i]];
    }
    free(names->ids);
    free(names->names);
    names->ids = ids;
    names->names = strs;
    for( int i = 0; i < names->count; i++ )
        order[i] = i;
    qsort(order, (size_t)names->count, sizeof(int), imp_by_name);
    names->by_name = order;
}

static void
imp_names_free(struct ToriRSMapEdImportNames* names)
{
    for( int i = 0; i < names->count; i++ )
        free(names->names[i]);
    free(names->names);
    free(names->ids);
    free(names->by_name);
    memset(names, 0, sizeof(*names));
}

/** Read one name table or member index: `id=name` lines (a bare `name` is
 *  unpinned and has no id a client sees: not a placement's). */
static void
imp_names_read(
    struct ToriRSMapEdImportNames* names,
    const char* content_dir,
    const char* rel)
{
    char* text = imp_read(content_dir, rel, NULL);
    char* save;

    if( !text )
        return;
    for( char* line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save) )
    {
        char* eq;
        char* end;
        char* name;
        long long id;

        while( *line == ' ' || *line == '\t' )
            line++;
        if( !isdigit((unsigned char)line[0]) )
            continue;
        id = strtoll(line, &eq, 10);
        if( *eq != '=' )
            continue;
        name = eq + 1;
        end = strstr(name, " //");
        if( end )
            *end = '\0';
        end = name + strcspn(name, " \t\r");
        *end = '\0';
        if( name[0] )
            imp_names_add(names, (int64_t)id, name);
    }
    free(text);
}

const char*
ToriRSMapEdImport_WorldName(
    const struct ToriRSMapEdImportWorld* world,
    enum ToriRSMapEdImportType type,
    int64_t id)
{
    const struct ToriRSMapEdImportNames* names;
    int lo = 0;
    int hi;

    assert(world);
    names = &world->names[type];
    hi = names->count - 1;
    while( lo <= hi )
    {
        int const mid = (lo + hi) / 2;
        if( names->ids[mid] == id )
        {
            /* The first line of that id. */
            int at = mid;
            while( at > 0 && names->ids[at - 1] == id )
                at--;
            return names->names[at];
        }
        if( names->ids[mid] < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

int64_t
ToriRSMapEdImport_WorldId(
    const struct ToriRSMapEdImportWorld* world,
    enum ToriRSMapEdImportType type,
    const char* name)
{
    const struct ToriRSMapEdImportNames* names;
    int lo = 0;
    int hi;

    assert(world);
    assert(name);
    names = &world->names[type];
    hi = names->count - 1;
    while( lo <= hi )
    {
        int const mid = (lo + hi) / 2;
        int const c = strcmp(names->names[names->by_name[mid]], name);
        if( c == 0 )
        {
            int at = mid;
            while( at > 0 && strcmp(names->names[names->by_name[at - 1]], name) == 0 )
                at--;
            return names->ids[names->by_name[at]];
        }
        if( c < 0 )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

/* ---- a world ----------------------------------------------------------------- */

/** "configs = a b c" in [sources] -> out[] ("a", "b", "c"). */
static int
imp_ini_list(
    const char* text,
    const char* key,
    char (*out)[160],
    int max)
{
    const char* at = text;
    int in_sources = 0;
    size_t const key_length = strlen(key);

    while( *at )
    {
        const char* end = strchr(at, '\n');
        size_t const length = end ? (size_t)(end - at) : strlen(at);
        char line[2048];
        char* s;

        snprintf(line, sizeof(line), "%.*s", (int)(length < sizeof(line) ? length : sizeof(line) - 1), at);
        at = end ? end + 1 : at + length;
        s = line;
        while( *s == ' ' || *s == '\t' )
            s++;
        if( *s == '[' )
        {
            in_sources = strncmp(s, "[sources]", 9) == 0;
            continue;
        }
        if( !in_sources || strncmp(s, key, key_length) != 0 )
            continue;
        s += key_length;
        while( *s == ' ' || *s == '\t' )
            s++;
        if( *s != '=' )
            continue;
        s++;
        {
            int count = 0;
            char* save;
            for( char* tok = strtok_r(s, " \t\r", &save); tok && count < max; tok = strtok_r(NULL, " \t\r", &save) )
                snprintf(out[count++], 160, "%s", tok);
            return count;
        }
    }
    return 0;
}

static int
imp_square_cmp(
    const void* a,
    const void* b)
{
    return *(const int*)a - *(const int*)b;
}

void
ToriRSMapEdImport_WorldLoad(
    struct ToriRSMapEdImportWorld* out,
    const char* content_dir,
    const char* name)
{
    char rel[400];
    char* text;
    int labelled;

    assert(out);
    assert(content_dir);
    assert(name);
    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "%s", name);

    labelled = strncmp(name, "osrs", 4) == 0 && name[4] != '\0';
    for( const char* c = name + 4; labelled && *c; c++ )
        if( !isdigit((unsigned char)*c) )
            labelled = 0;
    out->frozen = labelled;

    for( const char* c = name; *c; c++ )
    {
        if( !(islower((unsigned char)*c) || isdigit((unsigned char)*c) || *c == '_') )
        {
            snprintf(out->why, sizeof(out->why), "\"%s\" is not a world's name", name);
            return;
        }
    }
    if( !name[0] )
    {
        snprintf(out->why, sizeof(out->why), "no source world named");
        return;
    }

    snprintf(rel, sizeof(rel), "pack/%s/pack_revconfig_%s.ini", name, name);
    text = imp_read(content_dir, rel, NULL);
    if( !text )
    {
        snprintf(out->why, sizeof(out->why), "%s cannot be read: no such world in this tree", rel);
        return;
    }
    out->configs_root_count = imp_ini_list(text, "configs", out->configs_roots, 8);
    free(text);

    /* The spawn files it builds: its list names every one. */
    snprintf(rel, sizeof(rel), "pack/%s/spawn.packsources", name);
    text = imp_read(content_dir, rel, NULL);
    if( !text )
    {
        snprintf(out->why, sizeof(out->why), "%s cannot be read: the world's lists were never written "
                 "(tools/revconfig_lists.py convert)", rel);
        return;
    }
    {
        int capacity = 0;

        for( char* at = text; *at; )
        {
            char* end = strchr(at, '\n');
            char* line = at;
            size_t n;

            if( end )
                *end = '\0';
            at = end ? end + 1 : at + strlen(at);
            while( *line == ' ' || *line == '\t' )
                line++;
            n = strlen(line);
            while( n > 0 && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t') )
                line[--n] = '\0';
            if( n < 7 || strcmp(line + n - 6, ".spawn") != 0 || line[0] == ';' || line[0] == '#'
                || (line[0] == '/' && line[1] == '/') )
                continue;
            if( out->spawn_file_count == capacity )
            {
                capacity = capacity ? capacity * 2 : 256;
                out->spawn_files = realloc(out->spawn_files, (size_t)capacity * sizeof(*out->spawn_files));
                assert(out->spawn_files);
            }
            out->spawn_files[out->spawn_file_count] = strdup(line);
            assert(out->spawn_files[out->spawn_file_count]);
            out->spawn_file_count++;
        }
    }
    free(text);

    /* The squares it builds, each with its file. */
    snprintf(rel, sizeof(rel), "pack/%s/5_maps.pack", name);
    text = imp_read(content_dir, rel, NULL);
    if( !text )
    {
        snprintf(out->why, sizeof(out->why), "%s cannot be read: the world's pack files were never generated", rel);
        return;
    }
    {
        int capacity = 0;
        int* order;
        int* keys;
        char** paths;
        char* save;

        for( char* line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save) )
        {
            int mx;
            int mz;
            char* file = strstr(line, "file(\"");
            char* m = strchr(line, '=');
            char* close;
            char stem[300];

            if( !m || !file || line[0] == ';' )
                continue;
            m++;
            while( *m == ' ' )
                m++;
            if( sscanf(m, "m%d_%d", &mx, &mz) != 2 )
                continue;
            file += 6;
            close = strchr(file, '"');
            if( !close )
                continue;
            *close = '\0';
            snprintf(stem, sizeof(stem), "maps/%s", file);
            if( out->square_count == capacity )
            {
                capacity = capacity ? capacity * 2 : 1024;
                out->square_keys = realloc(out->square_keys, (size_t)capacity * sizeof(int));
                out->square_paths = realloc(out->square_paths, (size_t)capacity * sizeof(char*));
                assert(out->square_keys);
                assert(out->square_paths);
            }
            out->square_keys[out->square_count] = (mx << 8) | mz;
            out->square_paths[out->square_count] = imp_strdup(stem);
            out->square_count++;
        }
        free(text);
        /* Sorted by key, for the lookup. */
        order = malloc((size_t)(out->square_count + 1) * 2 * sizeof(int));
        assert(order);
        for( int i = 0; i < out->square_count; i++ )
        {
            order[i * 2] = out->square_keys[i];
            order[i * 2 + 1] = i;
        }
        qsort(order, (size_t)out->square_count, 2 * sizeof(int), imp_square_cmp);
        keys = malloc((size_t)(out->square_count + 1) * sizeof(int));
        paths = malloc((size_t)(out->square_count + 1) * sizeof(char*));
        assert(keys);
        assert(paths);
        for( int i = 0; i < out->square_count; i++ )
        {
            keys[i] = order[i * 2];
            paths[i] = out->square_paths[order[i * 2 + 1]];
        }
        free(out->square_keys);
        free(out->square_paths);
        free(order);
        out->square_keys = keys;
        out->square_paths = paths;
    }

    /* The ids: the record namespaces' lines of the client configs pack. */
    snprintf(rel, sizeof(rel), "pack/%s/2_configs.client.pack", name);
    text = imp_read(content_dir, rel, NULL);
    if( text )
    {
        char* save;
        for( char* line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save) )
        {
            char type[32];
            char* at = strchr(line, '=');
            char* files;
            int t;
            char* save2;

            if( !at || line[0] == ';' )
                continue;
            if( sscanf(at + 1, " %31s", type) != 1 )
                continue;
            t = imp_type_parse(type);
            files = strchr(line, '@');
            if( t < 0 || !files )
                continue;
            for( char* tok = strtok_r(files + 1, " \t\r", &save2); tok; tok = strtok_r(NULL, " \t\r", &save2) )
            {
                char path[1024];
                if( strchr(tok, '(') )
                    continue;
                snprintf(path, sizeof(path), "pack/%s/%s", name, tok);
                imp_normalise(path);
                imp_names_read(&out->names[t], content_dir, path);
            }
        }
        free(text);
    }
    for( int t = 0; t < TORIRSMAPED_IMPORT_TYPE_COUNT; t++ )
        imp_names_finish(&out->names[t]);
    out->readable = 1;
}

void
ToriRSMapEdImport_WorldFree(struct ToriRSMapEdImportWorld* world)
{
    if( !world )
        return;
    for( int i = 0; i < world->square_count; i++ )
        free(world->square_paths[i]);
    free(world->square_paths);
    free(world->square_keys);
    for( int t = 0; t < TORIRSMAPED_IMPORT_TYPE_COUNT; t++ )
        imp_names_free(&world->names[t]);
    for( int i = 0; i < world->spawn_file_count; i++ )
        free(world->spawn_files[i]);
    free(world->spawn_files);
    memset(world, 0, sizeof(*world));
}

const char*
ToriRSMapEdImport_WorldSquare(
    const struct ToriRSMapEdImportWorld* world,
    int map_x,
    int map_z)
{
    int const key = (map_x << 8) | map_z;
    int lo = 0;
    int hi;

    assert(world);
    hi = world->square_count - 1;
    while( lo <= hi )
    {
        int const mid = (lo + hi) / 2;
        if( world->square_keys[mid] == key )
            return world->square_paths[mid];
        if( world->square_keys[mid] < key )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* ---- records ------------------------------------------------------------------ */

struct imp_record_scan
{
    const char* ext;
    /** The server pass: "<content>/server/scripts/", the prefix each block's
     *  file is named relative to (its layer path); NULL in the client pass. */
    const char* server_prefix;
    /** The source records whose server layers are collected (records index
     *  -> the caller's record), NULL when not. */
    struct ToriRSMapEdImportRecord** layers_of;
    struct ToriRSMapEdImportRecord* records;
    int count;
    int source;
    /* Per record: the joined block text being collected. */
    char** text;
    size_t* length;
};

static struct ToriRSMapEdImportRecord*
imp_scan_find(
    struct imp_record_scan* scan,
    const char* name,
    size_t name_length,
    int* out_index)
{
    for( int i = 0; i < scan->count; i++ )
    {
        if( strlen(scan->records[i].name) == name_length && strncmp(scan->records[i].name, name, name_length) == 0 )
        {
            *out_index = i;
            return &scan->records[i];
        }
    }
    return NULL;
}

static void
imp_scan_append(
    struct imp_record_scan* scan,
    int index,
    const char* line,
    size_t length)
{
    scan->text[index] = realloc(scan->text[index], scan->length[index] + length + 2);
    assert(scan->text[index]);
    memcpy(scan->text[index] + scan->length[index], line, length);
    scan->length[index] += length;
    scan->text[index][scan->length[index]++] = '\n';
    scan->text[index][scan->length[index]] = '\0';
}

/** Collect the [name] blocks of the wanted records from one file. */
static void
imp_scan_file(
    struct imp_record_scan* scan,
    const char* path)
{
    char* text = imp_read("", path, NULL);
    int current = -1;

    if( !text )
        return;
    for( char* at = text; *at; )
    {
        char* end = strchr(at, '\n');
        size_t length = end ? (size_t)(end - at) : strlen(at);
        char* line = at;

        at = end ? end + 1 : at + length;
        while( length > 0 && (line[length - 1] == '\r' || line[length - 1] == ' ' || line[length - 1] == '\t') )
            length--;
        if( line[0] == '[' )
        {
            char* close = memchr(line, ']', length);
            current = -1;
            if( close )
                (void)imp_scan_find(scan, line + 1, (size_t)(close - line - 1), &current);
        }
        if( current < 0 || length == 0 || (length >= 2 && line[0] == '/' && line[1] == '/') )
            continue;
        imp_scan_append(scan, current, line, length);
        /* The server pass also keeps each file's block apart: a COPY writes
         * them as the target's own overlay (one layer per file). */
        if( scan->server_prefix && scan->layers_of && strncmp(path, scan->server_prefix, strlen(scan->server_prefix)) == 0 )
        {
            struct ToriRSMapEdImportRecord* r = scan->layers_of[current];
            const char* rel = path + strlen(scan->server_prefix);
            int at = -1;
            for( int i = 0; i < r->server_count && at < 0; i++ )
                if( strcmp(r->server_paths[i], rel) == 0 )
                    at = i;
            if( at < 0 && r->server_count < TORIRSMAPED_IMPORT_SERVER_LAYERS && strlen(rel) < sizeof(r->server_paths[0]) )
            {
                at = r->server_count++;
                snprintf(r->server_paths[at], sizeof(r->server_paths[at]), "%s", rel);
                r->server_texts[at] = NULL;
            }
            if( at >= 0 )
            {
                size_t const old = r->server_texts[at] ? strlen(r->server_texts[at]) : 0;
                r->server_texts[at] = realloc(r->server_texts[at], old + length + 2);
                assert(r->server_texts[at]);
                memcpy(r->server_texts[at] + old, line, length);
                r->server_texts[at][old + length] = '\n';
                r->server_texts[at][old + length + 1] = '\0';
            }
        }
    }
    free(text);
}

static void
imp_scan_dir(
    struct imp_record_scan* scan,
    const char* dir_path,
    int depth)
{
    DIR* dir = opendir(dir_path);
    struct dirent* entry;
    size_t const ext_length = strlen(scan->ext);

    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        char path[2048];
        struct stat st;
        size_t const name_length = strlen(entry->d_name);

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir_path, entry->d_name);
        if( name_length > ext_length + 1 && entry->d_name[name_length - ext_length - 1] == '.'
            && strcmp(entry->d_name + name_length - ext_length, scan->ext) == 0 )
        {
            imp_scan_file(scan, path);
            continue;
        }
        /* Directories by stat only when the name has no extension worth a
         * look: a tree of a few thousand folders. */
        if( depth < 12 && !strchr(entry->d_name, '.') && stat(path, &st) == 0 && S_ISDIR(st.st_mode) )
            imp_scan_dir(scan, path, depth + 1);
    }
    closedir(dir);
}

static int
imp_field_int(
    const char* text,
    const char* key,
    int fallback)
{
    size_t const key_length = strlen(key);
    for( const char* at = text; at && *at; )
    {
        if( strncmp(at, key, key_length) == 0 && at[key_length] == '=' && isdigit((unsigned char)at[key_length + 1]) )
            return atoi(at + key_length + 1);
        at = strchr(at, '\n');
        if( at )
            at++;
    }
    return fallback;
}

void
ToriRSMapEdImport_RecordFree(struct ToriRSMapEdImportRecord* record)
{
    if( !record )
        return;
    free(record->source_text);
    record->source_text = NULL;
    for( int i = 0; i < record->server_count; i++ )
        free(record->server_texts[i]);
    record->server_count = 0;
}

void
ToriRSMapEdImport_RecordsRead(
    const char* content_dir,
    const struct ToriRSMapEdImportWorld* world,
    int source,
    struct ToriRSMapEdImportRecord* records,
    int count)
{
    assert(content_dir);
    assert(world);
    assert(records || count == 0);

    for( int t = 0; t < TORIRSMAPED_IMPORT_TYPE_COUNT; t++ )
    {
        struct imp_record_scan scan;
        struct ToriRSMapEdImportRecord** of_type;
        int n = 0;

        memset(&scan, 0, sizeof(scan));
        scan.ext = ToriRSMapEdImport_TypeName((enum ToriRSMapEdImportType)t);
        of_type = malloc((size_t)(count + 1) * sizeof(*of_type));
        assert(of_type);
        for( int i = 0; i < count; i++ )
            if( (int)records[i].type == t )
                of_type[n++] = &records[i];
        if( n == 0 )
        {
            free(of_type);
            continue;
        }
        /* The scan works on a contiguous copy, written back after. */
        scan.records = malloc((size_t)n * sizeof(*scan.records));
        scan.text = calloc((size_t)n, sizeof(char*));
        scan.length = calloc((size_t)n, sizeof(size_t));
        assert(scan.records);
        assert(scan.text);
        assert(scan.length);
        for( int i = 0; i < n; i++ )
            scan.records[i] = *of_type[i];
        scan.count = n;
        scan.source = source;
        /* The client roots (configs/...) first: their blocks are what a COPY
         * writes, as the world's own client record. The server sections
         * under server/scripts/ count in the comparison only. */
        {
            size_t* client_length = calloc((size_t)n, sizeof(size_t));
            assert(client_length);
            for( int pass = 0; pass < 2; pass++ )
            {
                char server_prefix[1400];
                snprintf(server_prefix, sizeof(server_prefix), "%s/server/scripts/", content_dir);
                scan.server_prefix = pass == 1 && source ? server_prefix : NULL;
                scan.layers_of = pass == 1 && source ? of_type : NULL;
                for( int r = 0; r < world->configs_root_count; r++ )
                {
                    char dir[1400];
                    int const client_root = strncmp(world->configs_roots[r], "configs/", 8) == 0;
                    if( client_root != (pass == 0) )
                        continue;
                    snprintf(dir, sizeof(dir), "%s/%s", content_dir, world->configs_roots[r]);
                    imp_scan_dir(&scan, dir, 0);
                }
                if( pass == 0 )
                    for( int i = 0; i < n; i++ )
                        client_length[i] = scan.length[i];
            }
            for( int i = 0; i < n; i++ )
                scan.records[i].length = (int)client_length[i];
            free(client_length);
        }
        for( int i = 0; i < n; i++ )
        {
            uint32_t const hash = scan.text[i] ? imp_fnv(IMP_FNV_SEED, scan.text[i], scan.length[i]) : 0;
            struct ToriRSMapEdImportRecord* record = of_type[i];
            size_t const client = (size_t)scan.records[i].length;
            if( source )
            {
                record->source_hash = hash;
                free(record->source_text);
                record->source_text = NULL;
                if( client > 0 )
                {
                    record->source_text = malloc(client + 1);
                    assert(record->source_text);
                    memcpy(record->source_text, scan.text[i], client);
                    record->source_text[client] = '\0';
                }
                record->width = scan.text[i] ? imp_field_int(scan.text[i], "width", 1) : 1;
                record->length = scan.text[i] ? imp_field_int(scan.text[i], "length", 1) : 1;
                free(scan.text[i]);
            }
            else
            {
                record->target_hash = hash;
                free(scan.text[i]);
            }
        }
        free(scan.records);
        free(scan.text);
        free(scan.length);
        free(of_type);
    }
}

/* ---- spawns ------------------------------------------------------------------- */

void
ToriRSMapEdImport_SpawnsFree(struct ToriRSMapEdImportSpawns* spawns)
{
    if( !spawns )
        return;
    free(spawns->rows);
    memset(spawns, 0, sizeof(*spawns));
}

static void
imp_spawns_push(
    struct ToriRSMapEdImportSpawns* spawns,
    const struct Editor_SpawnRow* row,
    int edited)
{
    if( spawns->count == spawns->capacity )
    {
        spawns->capacity = spawns->capacity ? spawns->capacity * 2 : 64;
        spawns->rows = realloc(spawns->rows, (size_t)spawns->capacity * sizeof(*spawns->rows));
        assert(spawns->rows);
    }
    spawns->rows[spawns->count].row = *row;
    spawns->rows[spawns->count].edited = edited;
    spawns->count++;
}

struct imp_spawn_walk
{
    int x0;
    int z0;
    int x1;
    int z1;
    uint32_t levels;
    const char* skip;
    struct ToriRSMapEdImportSpawns* rows;
    struct ToriRSMapEdImportSpawns suppress;
};

static int
imp_in_rect(
    const struct imp_spawn_walk* walk,
    const struct Editor_SpawnRow* row)
{
    return row->abs_x >= walk->x0 && row->abs_x < walk->x1 && row->abs_z >= walk->z0 && row->abs_z < walk->z1
           && row->level >= 0 && row->level < 4 && (walk->levels & (1u << row->level));
}

/* One listed .spawn file's rows in the walk's rectangle; `in_edited`: a
 * file under an `edited` folder, whose suppression rows hide what they name. */
static void
imp_spawn_file(
    struct imp_spawn_walk* walk,
    const char* path,
    int in_edited)
{
    size_t size = 0;
    char* text = imp_read("", path, &size);
    struct Editor_SpawnFile file;

    if( !text )
        return;
    Editor_SpawnInit(&file);
    if( Editor_SpawnParse(&file, text, size).ok )
    {
        for( int i = 0; i < file.line_count; i++ )
        {
            const struct Editor_SpawnRow* row = &file.lines[i].row;
            if( file.lines[i].kind != EDITOR_SPAWN_LINE_ROW )
                continue;
            if( row->suppress )
            {
                if( in_edited )
                    imp_spawns_push(&walk->suppress, row, 0);
            }
            else if( imp_in_rect(walk, row) )
                imp_spawns_push(walk->rows, row, 0);
        }
    }
    Editor_SpawnFree(&file);
    free(text);
}

/* 1 when a folder of content-relative `rel` is named `edited`. */
static int
imp_spawn_in_edited(const char* rel)
{
    for( const char* at = strstr(rel, "edited/"); at; at = strstr(at + 1, "edited/") )
        if( at == rel || at[-1] == '/' )
            return 1;
    return 0;
}

void
ToriRSMapEdImport_SpawnsRead(
    const char* content_dir,
    const struct ToriRSMapEdImportWorld* world,
    int x0,
    int z0,
    int x1,
    int z1,
    uint32_t levels,
    const char* skip_dir,
    struct ToriRSMapEdImportSpawns* out)
{
    struct imp_spawn_walk walk;
    char skip[1400];

    assert(content_dir);
    assert(world);
    assert(out);
    memset(&walk, 0, sizeof(walk));
    walk.x0 = x0;
    walk.z0 = z0;
    walk.x1 = x1;
    walk.z1 = z1;
    walk.levels = levels;
    walk.rows = out;
    skip[0] = '\0';
    if( skip_dir && skip_dir[0] )
        snprintf(skip, sizeof(skip), "%s/", skip_dir);
    walk.skip = skip;
    /* The files the world's spawn.packsources names, in its order. */
    for( int f = 0; f < world->spawn_file_count; f++ )
    {
        char path[1400];
        const char* rel = world->spawn_files[f];

        if( skip[0] && strncmp(rel, skip, strlen(skip)) == 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", content_dir, rel);
        imp_spawn_file(&walk, path, imp_spawn_in_edited(rel));
    }
    /* A suppression row of an edited file hides the spawn it names. */
    for( int s = 0; s < walk.suppress.count; s++ )
    {
        const struct Editor_SpawnRow* hide = &walk.suppress.rows[s].row;
        for( int i = 0; i < out->count; i++ )
        {
            const struct Editor_SpawnRow* row = &out->rows[i].row;
            if( row->is_obj == hide->is_obj && row->abs_x == hide->abs_x && row->abs_z == hide->abs_z
                && row->level == hide->level && strcmp(row->name, hide->name) == 0 )
            {
                out->rows[i] = out->rows[out->count - 1];
                out->count--;
                break;
            }
        }
    }
    ToriRSMapEdImport_SpawnsFree(&walk.suppress);
}

/* ---- the planner ---------------------------------------------------------------- */

void
ToriRSMapEdImport_CmdsFree(struct ToriRSMapEdImportCmds* cmds)
{
    if( !cmds )
        return;
    free(cmds->commands);
    memset(cmds, 0, sizeof(*cmds));
}

void
ToriRSMapEdImport_CmdsPush(
    struct ToriRSMapEdImportCmds* cmds,
    const struct Editor_Cmd* command)
{
    assert(cmds);
    assert(command);
    if( cmds->count == cmds->capacity )
    {
        cmds->capacity = cmds->capacity ? cmds->capacity * 2 : 256;
        cmds->commands = realloc(cmds->commands, (size_t)cmds->capacity * sizeof(*cmds->commands));
        assert(cmds->commands);
    }
    cmds->commands[cmds->count++] = *command;
}

uint32_t
ToriRSMapEdImport_ChoiceFor(
    const struct ToriRSMapEdImportRequest* request,
    const char* type,
    const char* name,
    uint32_t allowed)
{
    uint32_t choice = request->record_default;

    assert(request);
    assert(type);
    assert(name);
    assert(allowed);
    for( int i = 0; i < request->choice_count; i++ )
        if( strcmp(request->choices[i].type, type) == 0 && strcmp(request->choices[i].name, name) == 0 )
            choice = request->choices[i].choice;
    if( choice > 2 || !(allowed & (1u << choice)) )
    {
        /* Narrowed: the first the problem allows, in the order copy, keep,
         * skip -- a missing record copies, a differing one keeps. */
        for( uint32_t c = 0; c < 3; c++ )
            if( allowed & (1u << c) )
                return c;
    }
    return choice;
}

uint32_t
ToriRSMapEdImport_RecordAllowed(const struct ToriRSMapEdImportRecord* record)
{
    assert(record);
    if( record->target_id >= 0 && record->source_hash == record->target_hash )
        return 1u << TORIRSMAPED_IMPORT_KEEP;
    if( record->target_id >= 0 )
        return (1u << TORIRSMAPED_IMPORT_KEEP) | (1u << TORIRSMAPED_IMPORT_SKIP);
    if( !record->source_text )
        return 1u << TORIRSMAPED_IMPORT_SKIP;
    return (1u << TORIRSMAPED_IMPORT_COPY) | (1u << TORIRSMAPED_IMPORT_SKIP);
}

void
ToriRSMapEdImport_RecordsDecide(
    const struct ToriRSMapEdImportRequest* request,
    struct ToriRSMapEdImportRecord* records,
    int count)
{
    assert(request);
    assert(records || count == 0);
    for( int i = 0; i < count; i++ )
        records[i].choice = ToriRSMapEdImport_ChoiceFor(request, ToriRSMapEdImport_TypeName(records[i].type),
            records[i].name, ToriRSMapEdImport_RecordAllowed(&records[i]));
}

static struct ToriRSMapEdImportProblem*
imp_problem(
    struct ToriRSMapEdImportAnswer* answer,
    uint32_t kind,
    const char* type,
    const char* name)
{
    struct ToriRSMapEdImportProblem* p;
    if( answer->problem_count >= TORIRSMAPED_IMPORT_PROBLEMS_MAX )
        return NULL;
    p = &answer->problems[answer->problem_count++];
    memset(p, 0, sizeof(*p));
    p->kind = kind;
    snprintf(p->type, sizeof(p->type), "%s", type ? type : "");
    snprintf(p->name, sizeof(p->name), "%s", name ? name : "");
    return p;
}

static void
imp_refuse(
    struct ToriRSMapEdImportAnswer* answer,
    uint32_t status,
    uint32_t kind,
    const char* text)
{
    struct ToriRSMapEdImportProblem* p;

    /* A refusal does nothing: no counts from a pass that got this far. */
    answer->count_count = 0;
    answer->commands = 0;
    p = imp_problem(answer, kind, NULL, NULL);
    if( p )
        snprintf(p->text, sizeof(p->text), "%s", text);
    answer->status = status;
    snprintf(answer->sentence, sizeof(answer->sentence), "Import refused: %s", text);
}

static struct ToriRSMapEdImportCount*
imp_count(
    struct ToriRSMapEdImportAnswer* answer,
    uint32_t feature)
{
    for( int i = 0; i < answer->count_count; i++ )
        if( answer->counts[i].feature == feature )
            return &answer->counts[i];
    assert(answer->count_count < TORIRSMAPED_IMPORT_FEATURE_COUNT);
    memset(&answer->counts[answer->count_count], 0, sizeof(answer->counts[0]));
    answer->counts[answer->count_count].feature = feature;
    return &answer->counts[answer->count_count++];
}

static const struct ToriRSMapEdImportRecord*
imp_record(
    const struct ToriRSMapEdImportInput* input,
    enum ToriRSMapEdImportType type,
    int64_t source_id,
    const char* name)
{
    for( int i = 0; i < input->record_count; i++ )
    {
        const struct ToriRSMapEdImportRecord* r = &input->records[i];
        if( r->type != type )
            continue;
        if( name ? strcmp(r->name, name) == 0 : r->source_id == source_id )
            return r;
    }
    return NULL;
}

/** What a placement of record `r` becomes: 1 and the target's id, or 0 when
 *  its placements are left out. */
static int
imp_record_target(
    const struct ToriRSMapEdImportRecord* r,
    int64_t* out_id)
{
    if( !r )
        return 0;
    if( r->target_id >= 0 && r->source_hash == r->target_hash )
    {
        *out_id = r->target_id;
        return 1;
    }
    if( r->choice == TORIRSMAPED_IMPORT_SKIP )
        return 0;
    if( r->target_id >= 0 && r->choice == TORIRSMAPED_IMPORT_KEEP )
    {
        *out_id = r->target_id;
        return 1;
    }
    if( r->target_id < 0 && r->choice == TORIRSMAPED_IMPORT_COPY && r->copied_id >= 0 )
    {
        *out_id = r->copied_id;
        return 1;
    }
    return 0;
}

static int
imp_floor_missing(
    const int* ids,
    int count,
    int id)
{
    for( int i = 0; i < count; i++ )
        if( ids[i] == id )
            return 1;
    return 0;
}

static void
imp_add_unique(
    int* ids,
    int* count,
    int max,
    int id)
{
    for( int i = 0; i < *count; i++ )
        if( ids[i] == id )
            return;
    if( *count < max )
        ids[(*count)++] = id;
}

/** The record row for (type, id or name), appended when new. */
static struct ToriRSMapEdImportRecord*
imp_collect_record(
    struct ToriRSMapEdImportRecord* records,
    int* count,
    int max,
    enum ToriRSMapEdImportType type,
    int64_t id,
    const char* name)
{
    for( int i = 0; i < *count; i++ )
    {
        if( records[i].type != type )
            continue;
        if( name ? strcmp(records[i].name, name) == 0 : records[i].source_id == id )
            return &records[i];
    }
    if( *count >= max )
        return NULL;
    memset(&records[*count], 0, sizeof(records[0]));
    records[*count].type = type;
    records[*count].source_id = id;
    records[*count].target_id = -1;
    records[*count].copied_id = -1;
    records[*count].width = 1;
    records[*count].length = 1;
    if( name )
        snprintf(records[*count].name, sizeof(records[0].name), "%s", name);
    return &records[(*count)++];
}

static int
imp_level_on(
    const struct ToriRSMapEdImportRequest* request,
    int level)
{
    return level >= 0 && level < EDITOR_SQUARE_LEVELS && (request->levels & (1u << level));
}

int
ToriRSMapEdImport_Collect(
    const struct ToriRSMapEdImportInput* input,
    struct ToriRSMapEdImportRecord* out_records,
    int max_records,
    int* out_underlays,
    int* out_underlay_count,
    int* out_overlays,
    int* out_overlay_count,
    int floors_max)
{
    const struct ToriRSMapEdImportRequest* request;
    int count = 0;

    assert(input);
    assert(input->request);
    assert(out_records);
    assert(out_underlays);
    assert(out_underlay_count);
    assert(out_overlays);
    assert(out_overlay_count);
    request = input->request;
    *out_underlay_count = 0;
    *out_overlay_count = 0;

    for( int sx = ToriRSMapEdImport_SquareOf(request->x0); sx <= ToriRSMapEdImport_SquareOf(request->x1 - 1); sx++ )
    {
        for( int sz = ToriRSMapEdImport_SquareOf(request->z0); sz <= ToriRSMapEdImport_SquareOf(request->z1 - 1);
             sz++ )
        {
            const struct Editor_Square* square = input->source_square(input->source_ctx, sx, sz);
            if( !square )
                continue;
            if( request->features & TORIRSMAPED_IMPORT_F_LOCS )
            {
                for( int i = 0; i < square->loc_count; i++ )
                {
                    const struct Editor_Loc* loc = &square->locs[i];
                    int const ax = sx * 64 + loc->x;
                    int const az = sz * 64 + loc->z;
                    struct ToriRSMapEdImportRecord* r;
                    if( ax < request->x0 || ax >= request->x1 || az < request->z0 || az >= request->z1
                        || !imp_level_on(request, loc->level) )
                        continue;
                    r = imp_collect_record(
                        out_records, &count, max_records, TORIRSMAPED_IMPORT_T_LOC, loc->loc_id, NULL);
                    if( r )
                        r->uses++;
                }
            }
            if( request->features & TORIRSMAPED_IMPORT_F_FLOORS )
            {
                for( int level = 0; level < EDITOR_SQUARE_LEVELS; level++ )
                {
                    if( !imp_level_on(request, level) )
                        continue;
                    for( int z = 0; z < 64; z++ )
                    {
                        for( int x = 0; x < 64; x++ )
                        {
                            int const ax = sx * 64 + x;
                            int const az = sz * 64 + z;
                            const struct Editor_Tile* tile = &square->tiles[Editor_TileIndex(x, z, level)];
                            if( ax < request->x0 || ax >= request->x1 || az < request->z0 || az >= request->z1 )
                                continue;
                            if( tile->underlay_id > 0 )
                                imp_add_unique(out_underlays, out_underlay_count, floors_max, tile->underlay_id - 1);
                            if( tile->has_overlay && tile->overlay_id > 0 )
                                imp_add_unique(out_overlays, out_overlay_count, floors_max, tile->overlay_id - 1);
                        }
                    }
                }
            }
        }
    }
    if( input->source_spawns )
    {
        for( int i = 0; i < input->source_spawns->count; i++ )
        {
            const struct Editor_SpawnRow* row = &input->source_spawns->rows[i].row;
            uint32_t const feature = row->is_obj ? TORIRSMAPED_IMPORT_F_OBJS : TORIRSMAPED_IMPORT_F_NPCS;
            struct ToriRSMapEdImportRecord* r;
            if( !(request->features & feature) )
                continue;
            r = imp_collect_record(out_records, &count, max_records,
                row->is_obj ? TORIRSMAPED_IMPORT_T_OBJ : TORIRSMAPED_IMPORT_T_NPC, -1, row->name);
            if( r )
                r->uses++;
        }
    }
    return count;
}

/** The loc's footprint in tiles (centrepieces take the record's size,
 *  turned with the rotation; everything else one tile). */
static void
imp_loc_size(
    const struct Editor_Loc* loc,
    const struct ToriRSMapEdImportRecord* r,
    int* out_w,
    int* out_l)
{
    int w = 1;
    int l = 1;
    if( r && (loc->shape == 10 || loc->shape == 11) )
    {
        w = r->width > 0 ? r->width : 1;
        l = r->length > 0 ? r->length : 1;
        if( loc->rotation & 1 )
        {
            int const t = w;
            w = l;
            l = t;
        }
    }
    *out_w = w;
    *out_l = l;
}

struct imp_dest_loc
{
    int map_x;
    int map_z;
    struct Editor_Loc loc;
    int matched;
};

static int
imp_locs_equal(
    const struct Editor_Loc* a,
    const struct Editor_Loc* b)
{
    return a->loc_id == b->loc_id && a->shape == b->shape && a->rotation == b->rotation && a->level == b->level
           && a->x == b->x && a->z == b->z;
}

static void
imp_spawn_cmd(
    struct ToriRSMapEdImportCmds* cmds,
    enum Editor_CmdKind kind,
    int adds,
    const struct Editor_SpawnRow* row)
{
    struct Editor_Cmd command;
    char key[EDITOR_DOC_KEY_MAX];

    Editor_SquareKey(key, ToriRSMapEdImport_SquareOf(row->abs_x), ToriRSMapEdImport_SquareOf(row->abs_z));
    Editor_CmdInit(&command, EDITOR_DOC_SPAWN, key, kind);
    command.has_before = !adds;
    command.has_after = adds;
    command.u.spawn.is_obj = row->is_obj;
    snprintf(command.u.spawn.name, sizeof(command.u.spawn.name), "%s", row->name);
    command.u.spawn.abs_x = row->abs_x;
    command.u.spawn.abs_z = row->abs_z;
    command.u.spawn.level = row->level;
    command.u.spawn.count = row->count < 1 ? 1 : row->count;
    ToriRSMapEdImport_CmdsPush(cmds, &command);
}

static int
imp_rows_same(
    const struct Editor_SpawnRow* a,
    const struct Editor_SpawnRow* b)
{
    return a->is_obj == b->is_obj && a->abs_x == b->abs_x && a->abs_z == b->abs_z && a->level == b->level
           && strcmp(a->name, b->name) == 0 && (a->count < 1 ? 1 : a->count) == (b->count < 1 ? 1 : b->count);
}

int
ToriRSMapEdImport_Plan(
    const struct ToriRSMapEdImportInput* input,
    struct ToriRSMapEdImportAnswer* answer,
    struct ToriRSMapEdImportCmds* cmds)
{
    const struct ToriRSMapEdImportRequest* request;
    int const first_command = cmds ? cmds->count : 0;
    int dx0;
    int dz0;
    int dx1;
    int dz1;
    int straddle = 0;
    char text[TORIRSMAPED_IMPORT_TEXT_MAX];

    assert(input);
    assert(input->request);
    assert(answer);
    assert(cmds);
    request = input->request;
    answer->status = 0;
    answer->op = request->op;
    answer->count_count = 0;
    answer->square_count = 0;

    if( input->target_frozen )
    {
        snprintf(text, sizeof(text),
            "%s is a labelled revision: its client half is its cache. Import into a world (New from %s)",
            input->target_name ? input->target_name : "the open world",
            input->target_name ? input->target_name : "it");
        imp_refuse(answer, 8 /* EDITOR_HOST_FROZEN */, TORIRSMAPED_IMPORT_P_FROZEN, text);
        return 0;
    }
    if( request->x1 <= request->x0 || request->z1 <= request->z0 || request->x0 < 0 || request->z0 < 0 )
    {
        imp_refuse(answer, 5, TORIRSMAPED_IMPORT_P_REQUEST, "the rectangle is empty");
        return 0;
    }
    if( request->x1 - request->x0 > TORIRSMAPED_IMPORT_SIDE_MAX || request->z1 - request->z0 > TORIRSMAPED_IMPORT_SIDE_MAX )
    {
        snprintf(text, sizeof(text), "the rectangle is %dx%d tiles: at most %d a side (4 squares)",
            request->x1 - request->x0, request->z1 - request->z0, TORIRSMAPED_IMPORT_SIDE_MAX);
        imp_refuse(answer, 5, TORIRSMAPED_IMPORT_P_REQUEST, text);
        return 0;
    }
    if( (request->dx % 8) != 0 || (request->dz % 8) != 0 )
    {
        snprintf(text, sizeof(text), "the offset %d,%d is not whole zones (a multiple of 8 on each axis)", request->dx,
            request->dz);
        imp_refuse(answer, 5, TORIRSMAPED_IMPORT_P_REQUEST, text);
        return 0;
    }
    if( (request->levels & 0xFu) == 0 || (request->levels & ~0xFu) )
    {
        imp_refuse(answer, 5, TORIRSMAPED_IMPORT_P_REQUEST, "no level chosen (levels 0 to 3)");
        return 0;
    }
    if( (request->features & TORIRSMAPED_IMPORT_F_ALL) == 0 )
    {
        imp_refuse(answer, 5, TORIRSMAPED_IMPORT_P_REQUEST, "no feature chosen");
        return 0;
    }
    dx0 = request->x0 + request->dx;
    dz0 = request->z0 + request->dz;
    dx1 = request->x1 + request->dx;
    dz1 = request->z1 + request->dz;
    if( dx0 < 0 || dz0 < 0 )
    {
        imp_refuse(answer, 5, TORIRSMAPED_IMPORT_P_REQUEST, "the offset puts the chunk off the map");
        return 0;
    }

    for( int sx = ToriRSMapEdImport_SquareOf(dx0); sx <= ToriRSMapEdImport_SquareOf(dx1 - 1); sx++ )
        for( int sz = ToriRSMapEdImport_SquareOf(dz0); sz <= ToriRSMapEdImport_SquareOf(dz1 - 1); sz++ )
            if( answer->square_count < TORIRSMAPED_IMPORT_SQUARES_MAX )
            {
                answer->squares[answer->square_count][0] = sx;
                answer->squares[answer->square_count][1] = sz;
                answer->square_count++;
            }

    for( int f = 0; f < TORIRSMAPED_IMPORT_FEATURE_COUNT; f++ )
        if( request->features & (1u << f) )
            (void)imp_count(answer, 1u << f);

    /* Records first: their problems head the list, the user's decisions. */
    for( int i = 0; i < input->record_count; i++ )
    {
        const struct ToriRSMapEdImportRecord* r = &input->records[i];
        const char* type = ToriRSMapEdImport_TypeName(r->type);
        struct ToriRSMapEdImportProblem* p;

        if( r->target_id >= 0 && r->source_hash == r->target_hash )
            continue;
        if( r->target_id < 0 )
        {
            p = imp_problem(answer, TORIRSMAPED_IMPORT_P_RECORD_MISSING, type, r->name[0] ? r->name : "?");
            if( !p )
                continue;
            /* No block in the source (it names the id but states nothing):
             * nothing to copy, so SKIP only. */
            p->allowed = ToriRSMapEdImport_RecordAllowed(r);
            snprintf(p->text, sizeof(p->text), "%s has no %s %s (source id %lld), used %d time%s%s",
                input->target_name ? input->target_name : "the open world", type, r->name, (long long)r->source_id,
                r->uses, r->uses == 1 ? "" : "s",
                r->choice != TORIRSMAPED_IMPORT_COPY ? ""
                : r->server_count > 0                 ? "; its server sections come too; models not checked"
                                                      : "; its models and animations are not checked");
        }
        else
        {
            p = imp_problem(answer, TORIRSMAPED_IMPORT_P_RECORD_DIFFERS, type, r->name);
            if( !p )
                continue;
            p->allowed = ToriRSMapEdImport_RecordAllowed(r);
            snprintf(p->text, sizeof(p->text), "both worlds have %s %s, with different content; used %d time%s",
                type, r->name, r->uses, r->uses == 1 ? "" : "s");
        }
        p->choice = r->choice;
        p->count = (uint32_t)r->uses;
    }
    if( input->missing_underlay_count + input->missing_overlay_count > 0 )
    {
        struct ToriRSMapEdImportProblem* p = imp_problem(answer, TORIRSMAPED_IMPORT_P_FLOOR_MISSING, "floor", "");
        if( p )
        {
            p->allowed = 1u << TORIRSMAPED_IMPORT_SKIP;
            p->choice = TORIRSMAPED_IMPORT_SKIP;
            p->count = (uint32_t)(input->missing_underlay_count + input->missing_overlay_count);
            snprintf(p->text, sizeof(p->text),
                "%d underlay and %d overlay id%s the target lacks: those tiles keep the target's floor",
                input->missing_underlay_count, input->missing_overlay_count,
                input->missing_underlay_count + input->missing_overlay_count == 1 ? "" : "s");
        }
    }

    /* ---- terrain: one TILE command per tile that changes --------------------- */
    if( request->features
        & (TORIRSMAPED_IMPORT_F_HEIGHTS | TORIRSMAPED_IMPORT_F_FLOORS | TORIRSMAPED_IMPORT_F_SETTINGS) )
    {
        int no_source = 0;
        for( int level = 0; level < EDITOR_SQUARE_LEVELS; level++ )
        {
            if( !imp_level_on(request, level) )
                continue;
            for( int az = request->z0; az < request->z1; az++ )
            {
                for( int ax = request->x0; ax < request->x1; ax++ )
                {
                    int const sx = ToriRSMapEdImport_SquareOf(ax);
                    int const sz = ToriRSMapEdImport_SquareOf(az);
                    int const tx = ax + request->dx;
                    int const tz = az + request->dz;
                    int const tsx = ToriRSMapEdImport_SquareOf(tx);
                    int const tsz = ToriRSMapEdImport_SquareOf(tz);
                    const struct Editor_Square* source = input->source_square(input->source_ctx, sx, sz);
                    const struct Editor_Square* target = input->target_square(input->target_ctx, tsx, tsz);
                    static const struct Editor_Tile empty;
                    const struct Editor_Tile* from;
                    struct Editor_Tile before;
                    struct Editor_Tile after;

                    if( !source )
                    {
                        no_source++;
                        continue;
                    }
                    from = &source->tiles[Editor_TileIndex(ax - sx * 64, az - sz * 64, level)];
                    before = target ? target->tiles[Editor_TileIndex(tx - tsx * 64, tz - tsz * 64, level)] : empty;
                    after = before;
                    if( request->features & TORIRSMAPED_IMPORT_F_HEIGHTS )
                    {
                        after.has_height = from->has_height;
                        after.height = from->height;
                        if( after.has_height != before.has_height || after.height != before.height )
                            imp_count(answer, TORIRSMAPED_IMPORT_F_HEIGHTS)->replaced++;
                    }
                    if( request->features & TORIRSMAPED_IMPORT_F_FLOORS )
                    {
                        int const u_missing = from->underlay_id > 0
                                              && imp_floor_missing(input->missing_underlays,
                                                  input->missing_underlay_count, from->underlay_id - 1);
                        int const o_missing = from->has_overlay && from->overlay_id > 0
                                              && imp_floor_missing(input->missing_overlays,
                                                  input->missing_overlay_count, from->overlay_id - 1);
                        if( !u_missing )
                            after.underlay_id = from->underlay_id;
                        if( !o_missing )
                        {
                            after.has_overlay = from->has_overlay;
                            after.overlay_id = from->overlay_id;
                            after.shape = from->shape;
                            after.rotation = from->rotation;
                        }
                        if( u_missing || o_missing )
                            imp_count(answer, TORIRSMAPED_IMPORT_F_FLOORS)->dropped++;
                        if( after.underlay_id != before.underlay_id || after.has_overlay != before.has_overlay
                            || after.overlay_id != before.overlay_id || after.shape != before.shape
                            || after.rotation != before.rotation )
                            imp_count(answer, TORIRSMAPED_IMPORT_F_FLOORS)->replaced++;
                    }
                    if( request->features & TORIRSMAPED_IMPORT_F_SETTINGS )
                    {
                        after.settings = from->settings;
                        if( after.settings != before.settings )
                            imp_count(answer, TORIRSMAPED_IMPORT_F_SETTINGS)->replaced++;
                    }
                    if( memcmp(&after, &before, sizeof(after)) != 0 )
                    {
                        struct Editor_Cmd command;
                        Editor_CmdInitSquare(&command, EDITOR_CMD_TILE, tsx, tsz);
                        command.has_before = 1;
                        command.has_after = 1;
                        command.u.tile.level = level;
                        command.u.tile.x = tx - tsx * 64;
                        command.u.tile.z = tz - tsz * 64;
                        command.u.tile.before = before;
                        command.u.tile.after = after;
                        ToriRSMapEdImport_CmdsPush(cmds, &command);
                    }
                }
            }
        }
        if( no_source > 0 )
        {
            struct ToriRSMapEdImportProblem* p = imp_problem(answer, TORIRSMAPED_IMPORT_P_NOTE, NULL, NULL);
            if( p )
            {
                p->count = (uint32_t)no_source;
                snprintf(p->text, sizeof(p->text),
                    "%d tile%s of the rectangle lie in squares the source does not have: left as they are",
                    no_source, no_source == 1 ? "" : "s");
            }
        }
    }

    /* ---- locs ------------------------------------------------------------------- */
    if( request->features & TORIRSMAPED_IMPORT_F_LOCS )
    {
        struct ToriRSMapEdImportCount* count = imp_count(answer, TORIRSMAPED_IMPORT_F_LOCS);
        int const add_rule = (request->add & TORIRSMAPED_IMPORT_F_LOCS) != 0;
        struct imp_dest_loc* incoming = NULL;
        int incoming_count = 0;
        int incoming_capacity = 0;
        int existing = 0;

        /* What arrives, in target coordinates and target ids. */
        for( int sx = ToriRSMapEdImport_SquareOf(request->x0); sx <= ToriRSMapEdImport_SquareOf(request->x1 - 1); sx++ )
        {
            for( int sz = ToriRSMapEdImport_SquareOf(request->z0); sz <= ToriRSMapEdImport_SquareOf(request->z1 - 1);
                 sz++ )
            {
                const struct Editor_Square* square = input->source_square(input->source_ctx, sx, sz);
                if( !square )
                    continue;
                for( int i = 0; i < square->loc_count; i++ )
                {
                    const struct Editor_Loc* loc = &square->locs[i];
                    int const ax = sx * 64 + loc->x;
                    int const az = sz * 64 + loc->z;
                    const struct ToriRSMapEdImportRecord* r;
                    int64_t id;
                    int w;
                    int l;
                    struct imp_dest_loc* d;

                    if( ax < request->x0 || ax >= request->x1 || az < request->z0 || az >= request->z1
                        || !imp_level_on(request, loc->level) )
                        continue;
                    r = imp_record(input, TORIRSMAPED_IMPORT_T_LOC, loc->loc_id, NULL);
                    if( !imp_record_target(r, &id) )
                    {
                        count->dropped++;
                        continue;
                    }
                    imp_loc_size(loc, r, &w, &l);
                    if( ax + w > request->x1 || az + l > request->z1 )
                        straddle++;
                    if( incoming_count == incoming_capacity )
                    {
                        incoming_capacity = incoming_capacity ? incoming_capacity * 2 : 64;
                        incoming = realloc(incoming, (size_t)incoming_capacity * sizeof(*incoming));
                        assert(incoming);
                    }
                    d = &incoming[incoming_count++];
                    d->map_x = ToriRSMapEdImport_SquareOf(ax + request->dx);
                    d->map_z = ToriRSMapEdImport_SquareOf(az + request->dz);
                    d->loc = *loc;
                    d->loc.loc_id = (int)id;
                    d->loc.x = ax + request->dx - d->map_x * 64;
                    d->loc.z = az + request->dz - d->map_z * 64;
                    d->matched = 0;
                }
            }
        }

        /* What is there: REPLACE takes it away unless the same loc arrives. */
        for( int s = 0; s < answer->square_count; s++ )
        {
            int const tsx = answer->squares[s][0];
            int const tsz = answer->squares[s][1];
            const struct Editor_Square* target = input->target_square(input->target_ctx, tsx, tsz);
            if( !target )
                continue;
            for( int i = 0; i < target->loc_count; i++ )
            {
                const struct Editor_Loc* loc = &target->locs[i];
                int const ax = tsx * 64 + loc->x;
                int const az = tsz * 64 + loc->z;
                int same = -1;
                if( ax < dx0 || ax >= dx1 || az < dz0 || az >= dz1 || !imp_level_on(request, loc->level) )
                    continue;
                existing++;
                for( int k = 0; k < incoming_count && same < 0; k++ )
                    if( !incoming[k].matched && incoming[k].map_x == tsx && incoming[k].map_z == tsz
                        && imp_locs_equal(&incoming[k].loc, loc) )
                        same = k;
                if( same >= 0 )
                {
                    /* Already there: neither removed nor added. */
                    incoming[same].matched = add_rule ? 2 : 1;
                    continue;
                }
                if( !add_rule )
                {
                    struct Editor_Cmd command;
                    Editor_CmdInitSquare(&command, EDITOR_CMD_LOC, tsx, tsz);
                    command.has_before = 1;
                    command.u.loc.before = *loc;
                    ToriRSMapEdImport_CmdsPush(cmds, &command);
                    count->removed++;
                }
            }
        }
        for( int k = 0; k < incoming_count; k++ )
        {
            struct Editor_Cmd command;
            const struct Editor_Square* target;
            int conflict = 0;

            if( incoming[k].matched == 2 )
            {
                count->dropped++; /* an exact duplicate under ADD */
                continue;
            }
            if( incoming[k].matched == 1 )
                continue;
            /* ADD keeps the target's: a loc of another type on the same
             * (level, tile, shape) stays, and this one is dropped. */
            target = input->target_square(input->target_ctx, incoming[k].map_x, incoming[k].map_z);
            if( add_rule && target )
            {
                for( int i = 0; i < target->loc_count && !conflict; i++ )
                {
                    const struct Editor_Loc* there = &target->locs[i];
                    conflict = there->level == incoming[k].loc.level && there->x == incoming[k].loc.x
                               && there->z == incoming[k].loc.z && there->shape == incoming[k].loc.shape;
                }
            }
            /* Two incoming locs on one key cannot both stand: the first wins. */
            for( int j = 0; j < k && !conflict; j++ )
                conflict = incoming[j].matched == 0 && incoming[j].map_x == incoming[k].map_x
                           && incoming[j].map_z == incoming[k].map_z && incoming[j].loc.level == incoming[k].loc.level
                           && incoming[j].loc.x == incoming[k].loc.x && incoming[j].loc.z == incoming[k].loc.z
                           && incoming[j].loc.shape == incoming[k].loc.shape;
            if( conflict )
            {
                count->dropped++;
                incoming[k].matched = 3;
                continue;
            }
            Editor_CmdInitSquare(&command, EDITOR_CMD_LOC, incoming[k].map_x, incoming[k].map_z);
            command.has_after = 1;
            command.u.loc.after = incoming[k].loc;
            ToriRSMapEdImport_CmdsPush(cmds, &command);
            count->added++;
        }
        if( existing > 0 )
        {
            struct ToriRSMapEdImportProblem* p = imp_problem(answer, TORIRSMAPED_IMPORT_P_OVERLAP, "loc", "");
            if( p )
            {
                p->count = (uint32_t)existing;
                snprintf(p->text, sizeof(p->text), "%d loc%s already in the destination: %s", existing,
                    existing == 1 ? "" : "s",
                    add_rule ? "ADD keeps them (a duplicate or a taken tile drops the incoming one)"
                             : "REPLACE removes them first");
            }
        }
        free(incoming);
    }
    if( straddle > 0 )
    {
        struct ToriRSMapEdImportProblem* p = imp_problem(answer, TORIRSMAPED_IMPORT_P_STRADDLE, "loc", "");
        if( p )
        {
            p->count = (uint32_t)straddle;
            snprintf(p->text, sizeof(p->text),
                "%d loc%s reach past the rectangle's edge: imported whole (a loc belongs to its origin tile)",
                straddle, straddle == 1 ? "" : "s");
        }
    }

    /* ---- spawns ------------------------------------------------------------------- */
    for( int pass = 0; pass < 2; pass++ )
    {
        uint32_t const feature = pass ? TORIRSMAPED_IMPORT_F_OBJS : TORIRSMAPED_IMPORT_F_NPCS;
        enum ToriRSMapEdImportType const type = pass ? TORIRSMAPED_IMPORT_T_OBJ : TORIRSMAPED_IMPORT_T_NPC;
        struct ToriRSMapEdImportCount* count;
        int const add_rule = (request->add & feature) != 0;
        unsigned char* kept;
        int existing = 0;
        int incoming_total = input->source_spawns ? input->source_spawns->count : 0;

        if( !(request->features & feature) )
            continue;
        count = imp_count(answer, feature);
        kept = calloc((size_t)incoming_total + 1, 1);
        assert(kept);
        /* kept[i]: 1 arrives, 2 already there, 0 left out. */
        for( int i = 0; i < incoming_total; i++ )
        {
            const struct Editor_SpawnRow* row = &input->source_spawns->rows[i].row;
            const struct ToriRSMapEdImportRecord* r;
            int64_t id;
            if( row->is_obj != pass )
                continue;
            r = imp_record(input, type, -1, row->name);
            if( !imp_record_target(r, &id) )
            {
                count->dropped++;
                continue;
            }
            kept[i] = 1;
        }
        if( input->target_spawns )
        {
            for( int t = 0; t < input->target_spawns->count; t++ )
            {
                const struct ToriRSMapEdImportSpawn* there = &input->target_spawns->rows[t];
                int same = -1;
                if( there->row.is_obj != pass || there->row.suppress )
                    continue;
                if( there->row.abs_x < dx0 || there->row.abs_x >= dx1 || there->row.abs_z < dz0
                    || there->row.abs_z >= dz1 || !imp_level_on(request, there->row.level) )
                    continue;
                existing++;
                for( int i = 0; i < incoming_total && same < 0; i++ )
                {
                    struct Editor_SpawnRow moved;
                    if( kept[i] != 1 )
                        continue;
                    moved = input->source_spawns->rows[i].row;
                    moved.abs_x += request->dx;
                    moved.abs_z += request->dz;
                    if( imp_rows_same(&moved, &there->row) )
                        same = i;
                }
                if( same >= 0 )
                {
                    kept[same] = 2;
                    if( add_rule )
                        count->dropped++;
                    continue;
                }
                if( !add_rule )
                {
                    if( there->edited )
                        imp_spawn_cmd(cmds, EDITOR_CMD_SPAWN, 0, &there->row);
                    else
                        imp_spawn_cmd(cmds, EDITOR_CMD_SPAWN_SUPPRESS, 1, &there->row);
                    count->removed++;
                }
            }
        }
        for( int i = 0; i < incoming_total; i++ )
        {
            struct Editor_SpawnRow moved;
            if( kept[i] != 1 )
                continue;
            /* Two equal rows in the source are one spawn placed twice: both
             * arrive, as both spawned there. */
            moved = input->source_spawns->rows[i].row;
            moved.abs_x += request->dx;
            moved.abs_z += request->dz;
            moved.suppress = 0;
            imp_spawn_cmd(cmds, EDITOR_CMD_SPAWN, 1, &moved);
            count->added++;
        }
        if( existing > 0 )
        {
            struct ToriRSMapEdImportProblem* p =
                imp_problem(answer, TORIRSMAPED_IMPORT_P_OVERLAP, ToriRSMapEdImport_TypeName(type), "");
            if( p )
            {
                p->count = (uint32_t)existing;
                snprintf(p->text, sizeof(p->text), "%d %s spawn%s already in the destination: %s", existing,
                    ToriRSMapEdImport_TypeName(type), existing == 1 ? "" : "s",
                    add_rule ? "ADD keeps them (an exact duplicate is dropped)"
                             : "REPLACE removes them (own rows deleted, others suppressed)");
            }
        }
        free(kept);
    }

    {
        struct ToriRSMapEdImportProblem* p = imp_problem(answer, TORIRSMAPED_IMPORT_P_NOTE, NULL, NULL);
        if( p )
            snprintf(p->text, sizeof(p->text),
                "not imported: undecoded square layers (2.bin to 4.bin), multiway zones, scripts and triggers");
    }

    /* The hash of what would be done: an APPLY checks it. */
    {
        uint32_t hash = IMP_FNV_SEED;
        for( int i = 0; i < cmds->count; i++ )
        {
            uint32_t const h = Editor_CmdHash(&cmds->commands[i]);
            hash = imp_fnv(hash, &h, sizeof(h));
        }
        hash = imp_fnv(hash, answer->counts, sizeof(answer->counts[0]) * (size_t)answer->count_count);
        answer->plan_hash = hash ? hash : 1;
    }
    answer->commands = (uint32_t)(cmds->count - first_command);
    {
        size_t at = 0;
        at += (size_t)snprintf(answer->sentence, sizeof(answer->sentence), "Import from %s: %dx%d tiles at %d,%d",
            request->source, request->x1 - request->x0, request->z1 - request->z0, request->x0, request->z0);
        if( request->dx || request->dz )
            at += (size_t)snprintf(answer->sentence + at, sizeof(answer->sentence) - at, " to %d,%d", dx0, dz0);
        for( int i = 0; i < answer->count_count && at < sizeof(answer->sentence); i++ )
        {
            const struct ToriRSMapEdImportCount* c = &answer->counts[i];
            /* Terrain counts tiles changed; the rest, things in and out. */
            if( c->feature & TORIRSMAPED_IMPORT_F_MERGEABLE )
                at += (size_t)snprintf(answer->sentence + at, sizeof(answer->sentence) - at, "%s %s +%u -%u",
                    i == 0 ? ":" : ",", ToriRSMapEdImport_FeatureName(c->feature), c->added, c->removed);
            else
                at += (size_t)snprintf(answer->sentence + at, sizeof(answer->sentence) - at, "%s %s %u tiles",
                    i == 0 ? ":" : ",", ToriRSMapEdImport_FeatureName(c->feature), c->replaced);
        }
    }
    return 1;
}
