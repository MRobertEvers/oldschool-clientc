/*
 * The `.spawn` text: the one parser (torirs_spawn_text.h). libc only.
 */
#include "torirs_spawn_text.h"

#include "rscache_dirkind.h"

#include <assert.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum SpawnSection
{
    SPAWN_NONE = 0,
    SPAWN_NPC,
    SPAWN_OBJ,
};

static void
report(
    const struct ToriRSSpawnTextReader* reader,
    const char* path,
    int line,
    const char* fmt,
    ...)
{
    char message[1024];
    int length;
    va_list args;

    length = snprintf(message, sizeof(message), "%s:%d: ", path, line);
    assert(length >= 0);
    if( (size_t)length >= sizeof(message) )
        length = (int)sizeof(message) - 1;
    va_start(args, fmt);
    vsnprintf(message + length, sizeof(message) - (size_t)length, fmt, args);
    va_end(args);
    reader->error(reader->user, path, line, message);
}

/* Strip a `//` comment and surrounding whitespace, in place: the server's
 * ToriRSServer_ContentCleanLine, which every content text format shares. */
static char*
clean_line(char* line)
{
    char* comment = strstr(line, "//");
    size_t length;

    if( comment )
        *comment = '\0';
    while( *line == ' ' || *line == '\t' )
        line++;
    length = strlen(line);
    while( length && (unsigned char)line[length - 1] <= ' ' )
        line[--length] = '\0';
    return line;
}

int
ToriRSSpawnText_EventIntern(
    struct ToriRSSpawnEvents* events,
    const char* name)
{
    size_t length;

    assert(events);
    assert(name);
    length = strlen(name);
    if( length == 0 || length >= TORIRS_SPAWN_EVENT_NAME )
        return -1;
    for( int i = 0; i < events->count; i++ )
    {
        if( strcmp(events->names[i], name) == 0 )
            return i;
    }
    if( events->count >= TORIRS_SPAWN_EVENT_MAX )
        return -1;
    memcpy(events->names[events->count], name, length + 1);
    return events->count++;
}

/* The index of the section header's `event=<name>`, interned; -1 when the
 * header names none. An over-long or extra name is a content error. */
static int
section_event(
    const struct ToriRSSpawnTextReader* reader,
    const char* path,
    int line_number,
    const char* line)
{
    const char* at = strstr(line, "event=");
    char name[TORIRS_SPAWN_EVENT_NAME];
    size_t length = 0;
    int index;

    if( !at )
        return -1;
    at += 6;
    while( at[length] && at[length] != ' ' && at[length] != '=' )
        length++;
    if( length == 0 || length >= sizeof(name) )
    {
        report(reader, path, line_number, "`%s` -- an event name is 1..%d characters\n", line,
               (int)sizeof(name) - 1);
        return -1;
    }
    memcpy(name, at, length);
    name[length] = '\0';
    index = ToriRSSpawnText_EventIntern(reader->events, name);
    if( index < 0 )
        report(reader, path, line_number, "more than %d world events tag .spawn sections\n",
               TORIRS_SPAWN_EVENT_MAX);
    return index;
}

int
ToriRSSpawnText_ParseFile(
    const struct ToriRSSpawnTextReader* reader,
    const char* path)
{
    FILE* file;
    char raw[512];
    enum SpawnSection section = SPAWN_NONE;
    int section_event_index = -1;
    int line_number = 0;

    assert(reader);
    assert(reader->resolve);
    assert(reader->error);
    assert(reader->npc);
    assert(reader->obj);
    assert(reader->suppression);
    assert(reader->events);
    assert(reader->unknown[TORIRS_SPAWN_NPC]);
    assert(reader->unknown[TORIRS_SPAWN_OBJ]);
    assert(path);

    file = fopen(path, "rb");
    if( !file )
        return 0;
    while( fgets(raw, sizeof(raw), file) )
    {
        char* line = clean_line(raw);
        char name[128];
        int x;
        int z;
        int level;
        int count;
        int id;
        int fields;
        int suppress;
        enum ToriRSSpawnKind kind;

        line_number++;
        if( !*line )
            continue;

        if( strncmp(line, "====", 4) == 0 )
        {
            section_event_index = -1;
            if( strstr(line, "NPC") )
            {
                section = SPAWN_NPC;
                section_event_index = section_event(reader, path, line_number, line);
            }
            else if( strstr(line, "OBJ") )
                section = SPAWN_OBJ;
            else
            {
                report(reader, path, line_number,
                       "`%s` \xE2\x80\x94 a .spawn file has ==== NPC ==== and "
                       "==== OBJ ==== sections and nothing else\n",
                       line);
                section = SPAWN_NONE;
            }
            if( section == SPAWN_OBJ && strstr(line, "event=") )
                report(reader, path, line_number, "`%s` -- only npc sections take an event\n",
                       line);
            continue;
        }
        if( section == SPAWN_NONE )
        {
            report(reader, path, line_number,
                   "`%s` before any ==== NPC ==== / ==== OBJ ==== header\n", line);
            continue;
        }
        kind = section == SPAWN_NPC ? TORIRS_SPAWN_NPC : TORIRS_SPAWN_OBJ;

        count = 1;
        fields = sscanf(line, "%127s %d %d %d %d", name, &x, &z, &level, &count);
        if( fields < 4 )
        {
            report(reader, path, line_number, "expected `<name> <x> <z> <level>%s`, got `%s`\n",
                   section == SPAWN_OBJ ? " [count]" : "", line);
            continue;
        }
        if( section == SPAWN_NPC && fields > 4 )
        {
            report(reader, path, line_number, "an npc spawn has no count\n");
            continue;
        }
        suppress = name[0] == '-';
        if( suppress )
            memmove(name, name + 1, strlen(name));
        if( !name[0] )
        {
            report(reader, path, line_number, "a suppression row names nothing\n");
            continue;
        }
        if( level < 0 || level > 3 )
        {
            report(reader, path, line_number, "level %d is not 0..3\n", level);
            continue;
        }
        if( count < 1 )
        {
            report(reader, path, line_number, "count %d is not at least 1\n", count);
            continue;
        }

        if( name[0] == '#' )
        {
            char* end = NULL;

            id = (int)strtol(name + 1, &end, 10);
            if( !end || *end != '\0' || id < 0 )
            {
                report(reader, path, line_number, "`%s` is not a valid #id\n", name);
                continue;
            }
            if( reader->id_known && !reader->id_known(reader->user, kind, id) )
            {
                report(reader, path, line_number, "`%s` is not %s\n", name,
                       reader->unknown[kind]);
                continue;
            }
        }
        else
        {
            id = reader->resolve(reader->user, kind, name);
            if( id < 0 )
            {
                report(reader, path, line_number, "`%s` is not %s\n", name,
                       reader->unknown[kind]);
                continue;
            }
        }

        if( suppress )
        {
            struct ToriRSSpawnSuppression row;

            row.is_obj = section == SPAWN_OBJ;
            row.id = id;
            row.x = x;
            row.z = z;
            row.level = level;
            row.matched = 0;
            reader->suppression(reader->user, path, line_number, &row);
        }
        else if( section == SPAWN_NPC )
        {
            struct ToriRSServerMapNpcSpawn row;

            row.npc_id = id;
            row.x = x;
            row.z = z;
            row.level = level;
            row.event = section_event_index;
            reader->npc(reader->user, path, line_number, &row);
        }
        else
        {
            struct ToriRSServerMapObjSpawn row;

            row.obj_id = id;
            row.count = count;
            row.x = x;
            row.z = z;
            row.level = level;
            reader->obj(reader->user, path, line_number, &row);
        }
    }
    fclose(file);
    return 1;
}

/* ---- the walk ------------------------------------------------------------- */

static int
has_suffix(
    const char* name,
    const char* suffix)
{
    size_t name_length = strlen(name);
    size_t suffix_length = strlen(suffix);

    return name_length >= suffix_length &&
           strcmp(name + name_length - suffix_length, suffix) == 0;
}

static int
path_is_dir(const char* path)
{
    struct stat st;

    return stat(path, &st) == 0 && (st.st_mode & S_IFDIR) != 0;
}

/* Each listed name is kept as one byte of kind (RSCache_DirEntryKind's, +1:
 * 0 unknown, 1 file, 2 directory) and the name after it: the listing's type
 * spares a stat() per entry (a world's spawn folders on Windows: ~20 us each). */
static int
name_order(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a + 1, *(const char* const*)b + 1);
}

/* ToriRSSpawnText_Walk below `dir`; `root`: the folder the caller named. A
 * revision's own folder (one that holds `.revision`) holds that revision's
 * spawns, named by its pack: a walk of the tree does not enter it. The marker
 * is found in the folder's own listing, not by a stat of `<dir>/.revision`
 * per folder (~10,000 of them on Windows, 2026-12-14). */
static void
spawn_walk(
    const char* dir,
    int root,
    void (*file)(
        void* user,
        const char* path),
    void* user)
{
    DIR* handle;
    struct dirent* entry;
    char** names = NULL;
    int count = 0;
    int capacity = 0;
    int revision = 0;
    char path[1024];

    handle = opendir(dir);
    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        if( strcmp(entry->d_name, ".revision") == 0 )
            revision = 1;
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 16;
            names = realloc(names, (size_t)capacity * sizeof(*names));
            assert(names);
        }
        {
            size_t length = strlen(entry->d_name);

            names[count] = malloc(length + 2);
            assert(names[count]);
            names[count][0] = (char)(RSCache_DirEntryKind(handle, entry) + 1);
            memcpy(names[count] + 1, entry->d_name, length + 1);
        }
        count++;
    }
    closedir(handle);
    if( count > 1 )
        qsort(names, (size_t)count, sizeof(*names), name_order);
    for( int i = 0; i < count; i++ )
    {
        const char* name = names[i] + 1;
        int kind = names[i][0] - 1;

        if( name[0] != '.' && (root || !revision) )
        {
            snprintf(path, sizeof(path), "%s/%s", dir, name);
            if( kind < 0 )
                kind = path_is_dir(path) ? 1 : 0;
            if( kind == 1 )
                spawn_walk(path, 0, file, user);
            else if( has_suffix(name, ".spawn") )
                file(user, path);
        }
        free(names[i]);
    }
    free(names);
}

void
ToriRSSpawnText_Walk(
    const char* dir,
    void (*file)(
        void* user,
        const char* path),
    void* user)
{
    assert(dir);
    assert(file);
    spawn_walk(dir, 1, file, user);
}

/* ---- suppressions --------------------------------------------------------- */

static int
suppressed(
    struct ToriRSSpawnSuppression* supps,
    int supp_count,
    int is_obj,
    int id,
    int x,
    int z,
    int level)
{
    for( int i = 0; i < supp_count; i++ )
    {
        struct ToriRSSpawnSuppression* row = &supps[i];

        if( row->is_obj == is_obj && row->id == id && row->x == x && row->z == z &&
            row->level == level )
        {
            row->matched = 1;
            return 1;
        }
    }
    return 0;
}

int
ToriRSSpawnText_Suppress(
    struct ToriRSServerMapNpcSpawn* npcs,
    int* npc_count,
    struct ToriRSServerMapObjSpawn* objs,
    int* obj_count,
    struct ToriRSSpawnSuppression* supps,
    int supp_count)
{
    int removed = 0;
    int kept;

    assert(npc_count);
    assert(obj_count);
    assert(*npc_count == 0 || npcs);
    assert(*obj_count == 0 || objs);
    assert(supp_count >= 0);
    if( supp_count == 0 )
        return 0;
    assert(supps);

    kept = 0;
    for( int i = 0; i < *npc_count; i++ )
    {
        const struct ToriRSServerMapNpcSpawn* spawn = &npcs[i];

        if( suppressed(supps, supp_count, 0, spawn->npc_id, spawn->x, spawn->z, spawn->level) )
            continue;
        npcs[kept++] = *spawn;
    }
    removed += *npc_count - kept;
    *npc_count = kept;

    kept = 0;
    for( int i = 0; i < *obj_count; i++ )
    {
        const struct ToriRSServerMapObjSpawn* spawn = &objs[i];

        if( suppressed(supps, supp_count, 1, spawn->obj_id, spawn->x, spawn->z, spawn->level) )
            continue;
        objs[kept++] = *spawn;
    }
    removed += *obj_count - kept;
    *obj_count = kept;
    return removed;
}
