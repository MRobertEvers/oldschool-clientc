/*
 * The server output's `mapspawns` index (torirspack_mapspawns.h).
 */
#include "torirspack_mapspawns.h"

#include "torirspack_server.h"

#include "../torirsserver/torirs_spawn_text.h"

#include "dat2disk.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Collect
{
    const struct RSCache_PackRevType* types[2];
    uint32_t bit;
    struct TorirsPack_Errors* errors;
    /* the file being read */
    const char* strip;
    /* the merge, before suppressions */
    struct ToriRSServerMapNpcSpawn* npcs;
    int npc_count;
    int npc_capacity;
    struct ToriRSServerMapObjSpawn* objs;
    int obj_count;
    int obj_capacity;
    struct ToriRSSpawnSuppression* supps;
    int supp_count;
    int supp_capacity;
    struct ToriRSMapSpawnsFile* files;
    int file_count;
    int file_capacity;
    struct ToriRSSpawnEvents* events;
    /* The spawn files the world's list replaces with its own copy (a
     * `<official> -> <copy>` line of pack/<world>/scripts.sources): not read;
     * the copy, under one of the spawn folders, is. */
    char** replaced;
    int replaced_count;
};

/* `<official> -> <copy>` lines of the scripts.sources beside the layout whose
 * official file is a `.spawn`: the world keeps its own copy of that spawn file
 * (a later revision's, tools/new_revision_scripts.py, or a world's), and the
 * official one stands for nothing in it (docs/PACK_REVCONFIG.md, "A world's
 * copy of an official script"). No list beside the layout: nothing replaced. */
static void
read_replaced(
    struct Collect* c,
    const char* layout_path,
    const char* content)
{
    char list[1600];
    char line[2048];
    const char* slash = strrchr(layout_path, '/');
    FILE* f;

    snprintf(list, sizeof(list), "%.*s/scripts.sources", slash ? (int)(slash - layout_path) : 1,
             slash ? layout_path : ".");
    f = fopen(list, "r");
    if( !f )
        return;
    while( fgets(line, sizeof(line), f) )
    {
        char* arrow = strstr(line, " -> ");
        char* p = line;
        char* end;

        while( *p == ' ' || *p == '\t' )
            p++;
        if( !arrow || p[0] == ';' || p[0] == '#' || (p[0] == '/' && p[1] == '/') )
            continue;
        end = arrow;
        while( end > p && (end[-1] == ' ' || end[-1] == '\t') )
            end--;
        if( end - p < 6 || strncmp(end - 6, ".spawn", 6) != 0 )
            continue;
        c->replaced = realloc(c->replaced, (size_t)(c->replaced_count + 1) * sizeof(*c->replaced));
        assert(c->replaced);
        c->replaced[c->replaced_count] = malloc(strlen(content) + (size_t)(end - p) + 2);
        assert(c->replaced[c->replaced_count]);
        sprintf(c->replaced[c->replaced_count], "%s/%.*s", content, (int)(end - p), p);
        c->replaced_count++;
    }
    fclose(f);
}

static void*
grow(
    void* array,
    int* capacity,
    int count,
    size_t element)
{
    if( count < *capacity )
        return array;
    *capacity = *capacity ? *capacity * 2 : 64;
    array = realloc(array, (size_t)*capacity * element);
    assert(array);
    return array;
}

static const struct RSCache_PackRevRecord*
listed(
    const struct Collect* c,
    enum ToriRSSpawnKind kind,
    const struct RSCache_PackRevRecord* record)
{
    return record && (record->outputs & c->bit) ? record : NULL;
}

static int
resolve(
    void* user,
    enum ToriRSSpawnKind kind,
    const char* name)
{
    const struct Collect* c = user;
    const struct RSCache_PackRevRecord* record =
        listed(c, kind, RSCache_PackRevRecordNamed(c->types[kind], name));

    return record ? (int)record->id : -1;
}

static int
id_known(
    void* user,
    enum ToriRSSpawnKind kind,
    int id)
{
    const struct Collect* c = user;

    return listed(c, kind, RSCache_PackRevRecordFind(c->types[kind], (uint32_t)id)) != NULL;
}

static void
error(
    void* user,
    const char* path,
    int line,
    const char* message)
{
    struct Collect* c = user;
    char prefix[1200];
    size_t prefix_length;
    size_t length;
    char text[1200];

    /* The parser's message is whole ("<path>:<line>: ...\n"); an error here
     * carries the file and line beside the text. */
    snprintf(prefix, sizeof(prefix), "%s:%d: ", path, line);
    prefix_length = strlen(prefix);
    if( strncmp(message, prefix, prefix_length) == 0 )
        message += prefix_length;
    snprintf(text, sizeof(text), "%s", message);
    length = strlen(text);
    while( length && (text[length - 1] == '\n' || text[length - 1] == '\r') )
        text[--length] = '\0';
    TorirsPack_ErrorAdd(c->errors, path, line, "%s", text);
}

static int
on_map(
    struct Collect* c,
    const char* path,
    int line,
    int x,
    int z)
{
    if( x >= 0 && z >= 0 && x < TORIRS_MAPSPAWNS_TILE_LIMIT && z < TORIRS_MAPSPAWNS_TILE_LIMIT )
        return 1;
    TorirsPack_ErrorAdd(c->errors, path, line,
                        "tile %d %d is off the map (0..%d): the mapspawns index has no square "
                        "for it",
                        x, z, TORIRS_MAPSPAWNS_TILE_LIMIT - 1);
    return 0;
}

static void
on_npc(
    void* user,
    const char* path,
    int line,
    const struct ToriRSServerMapNpcSpawn* row)
{
    struct Collect* c = user;

    if( !on_map(c, path, line, row->x, row->z) )
        return;
    c->npcs = grow(c->npcs, &c->npc_capacity, c->npc_count, sizeof(*c->npcs));
    c->npcs[c->npc_count++] = *row;
}

static void
on_obj(
    void* user,
    const char* path,
    int line,
    const struct ToriRSServerMapObjSpawn* row)
{
    struct Collect* c = user;

    if( !on_map(c, path, line, row->x, row->z) )
        return;
    c->objs = grow(c->objs, &c->obj_capacity, c->obj_count, sizeof(*c->objs));
    c->objs[c->obj_count++] = *row;
}

static void
on_suppression(
    void* user,
    const char* path,
    int line,
    const struct ToriRSSpawnSuppression* row)
{
    struct Collect* c = user;

    c->supps = grow(c->supps, &c->supp_capacity, c->supp_count, sizeof(*c->supps));
    c->supps[c->supp_count++] = *row;
}

/* The walk's callback: one file, its rows appended, its range recorded. */
static void
on_file(
    void* user,
    const char* path)
{
    struct Collect* c = user;
    struct ToriRSSpawnTextReader reader;
    struct ToriRSMapSpawnsFile* file;
    size_t strip_length = strlen(c->strip);
    const char* rel = path;

    for( int r = 0; r < c->replaced_count; r++ )
        if( strcmp(c->replaced[r], path) == 0 )
            return;
    if( strncmp(path, c->strip, strip_length) == 0 && path[strip_length] == '/' )
        rel = path + strip_length + 1;
    c->files = grow(c->files, &c->file_capacity, c->file_count, sizeof(*c->files));
    file = &c->files[c->file_count++];
    memset(file, 0, sizeof(*file));
    file->path = strdup(rel);
    assert(file->path);
    file->npc_first = (uint32_t)c->npc_count;
    file->obj_first = (uint32_t)c->obj_count;

    memset(&reader, 0, sizeof(reader));
    reader.user = c;
    reader.resolve = resolve;
    reader.id_known = id_known;
    reader.unknown[TORIRS_SPAWN_NPC] = "an npc the server output lists";
    reader.unknown[TORIRS_SPAWN_OBJ] = "an obj the server output lists";
    reader.error = error;
    reader.npc = on_npc;
    reader.obj = on_obj;
    reader.suppression = on_suppression;
    reader.events = c->events;
    if( !ToriRSSpawnText_ParseFile(&reader, path) )
        TorirsPack_ErrorAdd(c->errors, path, 0, "does not open");
    /* `files` may have moved: the parse adds no file, but be exact. */
    file = &c->files[c->file_count - 1];
    file->npc_count = (uint32_t)c->npc_count - file->npc_first;
    file->obj_count = (uint32_t)c->obj_count - file->obj_first;
}

int
TorirsPack_MapSpawnsCollect(
    const struct RSCache_PackRevConfig* config,
    int output,
    const char* content,
    const char* spawns_dir,
    struct ToriRSMapSpawns* out,
    struct TorirsPack_MapSpawnsStats* stats,
    struct TorirsPack_Errors* errors)
{
    struct Collect c;
    char dir[1600];
    int errors_before;
    int npc_kept = 0;
    int obj_kept = 0;

    assert(config);
    assert(output >= 0);
    assert(output < config->output_count);
    assert(content);
    assert(spawns_dir);
    assert(out);
    assert(stats);
    assert(errors);
    memset(out, 0, sizeof(*out));
    memset(stats, 0, sizeof(*stats));
    errors_before = errors->count;

    memset(&c, 0, sizeof(c));
    c.bit = 1u << output;
    c.errors = errors;
    c.events = &out->events;
    c.types[TORIRS_SPAWN_NPC] = RSCache_PackRevTypeNamed(config, "npc");
    c.types[TORIRS_SPAWN_OBJ] = RSCache_PackRevTypeNamed(config, "obj");
    if( !c.types[TORIRS_SPAWN_NPC] || !c.types[TORIRS_SPAWN_OBJ] )
        return TorirsPack_ErrorAdd(errors, config->path, 0,
                                   "the layout has no %s type: spawns name npcs and objs",
                                   c.types[TORIRS_SPAWN_NPC] ? "obj" : "npc");

    read_replaced(&c, config->path, content);
    /* The base tree, and a world's own spawn folder after it: `spawns` may
     * name several directories (ToriRSServer_ContentLoadSpawns). */
    {
        const char* word = spawns_dir;
        char dirs[4][1600];
        int d = 0;

        while( *word )
        {
            size_t length = strcspn(word, " ");

            if( length > 0 )
            {
                if( d == 4 )
                    return TorirsPack_ErrorAdd(errors, config->path, 0,
                                               "[sources] spawns: at most 4 directories");
                snprintf(dirs[d], sizeof(dirs[d]), "%s/%.*s", content, (int)length, word);
                c.strip = dirs[d];
                ToriRSSpawnText_Walk(dirs[d], on_file, &c);
                d++;
            }
            word += length;
            while( *word == ' ' )
                word++;
        }
        snprintf(dir, sizeof(dir), "%s", d ? dirs[0] : content);
    }
    stats->files = c.file_count;
    stats->npc_rows = c.npc_count;
    stats->obj_rows = c.obj_count;
    stats->suppression_rows = c.supp_count;

    /* The suppressions, file by file over the merge: a spawn goes when any
     * `-name` row (of any file) names it, exactly as one pass over the whole
     * merge removes it (ToriRSSpawnText_Suppress tries the suppressions in
     * the same order either way), and each file's survivors stay together, so
     * its range in the result is known. */
    for( int f = 0; f < c.file_count; f++ )
    {
        struct ToriRSMapSpawnsFile* file = &c.files[f];
        int n = (int)file->npc_count;
        int o = (int)file->obj_count;

        stats->suppressed += ToriRSSpawnText_Suppress(
            n ? c.npcs + file->npc_first : NULL, &n, o ? c.objs + file->obj_first : NULL, &o,
            c.supps, c.supp_count);
        if( n )
            memmove(c.npcs + npc_kept, c.npcs + file->npc_first, (size_t)n * sizeof(*c.npcs));
        if( o )
            memmove(c.objs + obj_kept, c.objs + file->obj_first, (size_t)o * sizeof(*c.objs));
        file->npc_first = (uint32_t)npc_kept;
        file->npc_count = (uint32_t)n;
        file->obj_first = (uint32_t)obj_kept;
        file->obj_count = (uint32_t)o;
        npc_kept += n;
        obj_kept += o;
    }
    for( int s = 0; s < c.supp_count; s++ )
    {
        if( !c.supps[s].matched )
        {
            stats->unmatched++;
            printf("  spawns     a suppression of %s %d at %d %d %d matched nothing\n",
                   c.supps[s].is_obj ? "obj" : "npc", c.supps[s].id, c.supps[s].x, c.supps[s].z,
                   c.supps[s].level);
        }
    }
    free(c.supps);
    for( int r = 0; r < c.replaced_count; r++ )
        free(c.replaced[r]);
    free(c.replaced);

    out->npcs = c.npcs;
    out->npc_count = npc_kept;
    out->objs = c.objs;
    out->obj_count = obj_kept;
    out->files = c.files;
    out->file_count = c.file_count;
    out->suppression_rows = (uint32_t)c.supp_count;
    out->suppressed = (uint32_t)stats->suppressed;
    return errors->count == errors_before;
}

int
TorirsPack_MapSpawnsAdd(
    struct TorirsPack_Server* server,
    const struct RSCache_PackRevConfig* config,
    int output,
    const struct TorirsPack_Sources* sources,
    struct ToriRSMapSpawnsEncoded* encoded)
{
    struct ToriRSMapSpawns spawns;
    struct TorirsPack_MapSpawnsStats stats;
    struct TorirsPack_Errors errors;
    static const uint32_t info_id = 0;
    int ok;

    assert(server);
    assert(config);
    assert(sources);
    assert(sources->spawns[0]);
    assert(encoded);
    memset(encoded, 0, sizeof(*encoded));
    memset(&errors, 0, sizeof(errors));
    ok = TorirsPack_MapSpawnsCollect(config, output, sources->content, sources->spawns, &spawns,
                                     &stats, &errors);
    for( int e = 0; e < errors.count; e++ )
    {
        const struct RSCache_PackRevError* error = &errors.list[e];

        if( error->line > 0 )
            fprintf(stderr, "%s:%d: %s\n", error->file, error->line, error->message);
        else
            fprintf(stderr, "%s: %s\n", error->file, error->message);
    }
    if( ok && spawns.npc_count + spawns.obj_count == 0 )
    {
        fprintf(stderr, "torirspack: [sources] spawns is %s/%s and no spawn stands there: "
                        "drop the line and the mapspawns index, or add spawns\n",
                sources->content, sources->spawns);
        ok = 0;
    }
    if( ok )
    {
        uint32_t square_bytes = 0;

        ToriRSMapSpawns_Encode(&spawns, encoded);
        for( int s = 0; s < encoded->square_count; s++ )
            square_bytes += encoded->square_sizes[s];
        printf("  spawns     %d file(s): %d npc row(s), %d obj row(s), %d "
               "suppression row(s) removing %d spawn(s) (%d matched nothing): %d npc and %d obj "
               "in %d square(s), %d event(s); %u + %u bytes\n",
               stats.files, stats.npc_rows, stats.obj_rows,
               stats.suppression_rows, stats.suppressed, stats.unmatched, spawns.npc_count,
               spawns.obj_count, encoded->square_count, spawns.events.count, encoded->info_size,
               square_bytes);
        ok = TorirsPack_ServerGroup(server, TORIRS_MAPSPAWNS_GROUP, 1, &info_id,
                                    (const uint8_t* const*)&encoded->info, &encoded->info_size) &&
             TorirsPack_ServerGroup(server, TORIRS_MAPSPAWNS_GROUP_SQUARES, encoded->square_count,
                                    encoded->square_ids, (const uint8_t* const*)encoded->squares,
                                    encoded->square_sizes);
    }
    else
        fprintf(stderr, "torirspack: the spawns did not read (%d error(s) above)\n", errors.count);
    TorirsPack_ErrorsFree(&errors);
    ToriRSMapSpawns_Free(&spawns);
    return ok;
}

/* ---- the gate ------------------------------------------------------------- */

int
TorirsPack_MapSpawnsRead(
    const char* server_dir,
    struct ToriRSMapSpawns* out,
    int* out_squares)
{
    struct RSCache_Dat2Disk* disk;
    struct TorirsPack_GroupFiles info;
    struct TorirsPack_GroupFiles squares;
    int index = 0;
    int group = 0;
    char why[512] = "";
    int ok = 0;

    assert(server_dir);
    assert(out);
    assert(out_squares);
    memset(out, 0, sizeof(*out));
    memset(&info, 0, sizeof(info));
    memset(&squares, 0, sizeof(squares));
    *out_squares = 0;
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(server_dir);
    if( !disk )
    {
        fprintf(stderr, "torirspack: %s is not a dat2 cache\n", server_dir);
        return 0;
    }
    if( !TorirsPack_FindNamedGroup(disk, TORIRS_MAPSPAWNS_GROUP, &index, &group) ||
        !TorirsPack_GroupFilesLoad(disk, index, group, &info) )
        snprintf(why, sizeof(why), "no `%s` group, or it does not load", TORIRS_MAPSPAWNS_GROUP);
    else if( !TorirsPack_FindNamedGroup(disk, TORIRS_MAPSPAWNS_GROUP_SQUARES, &index, &group) ||
             !TorirsPack_GroupFilesLoad(disk, index, group, &squares) )
        snprintf(why, sizeof(why), "no `%s` group, or it does not load",
                 TORIRS_MAPSPAWNS_GROUP_SQUARES);
    else if( info.count != 1 || info.ids[0] != 0 )
        snprintf(why, sizeof(why), "`%s` holds %d file(s), not the one file 0",
                 TORIRS_MAPSPAWNS_GROUP, info.count);
    else
    {
        printf("torirspack: %s: mapspawns in index %d\n", server_dir, index);
        ok = ToriRSMapSpawns_Decode(info.data[0], info.sizes[0], squares.count, squares.ids,
                                    (const uint8_t* const*)squares.data, squares.sizes, out, why,
                                    sizeof(why));
        *out_squares = squares.count;
    }
    if( !ok )
        fprintf(stderr, "torirspack: %s: the mapspawns index: %s\n", server_dir, why);
    TorirsPack_GroupFilesFree(&info);
    TorirsPack_GroupFilesFree(&squares);
    RSCache_Dat2DiskFree(disk);
    return ok;
}

static int
note(
    int* shown,
    FILE* out,
    const char* fmt,
    ...)
{
    va_list args;

    if( (*shown)++ < 20 )
    {
        va_start(args, fmt);
        vfprintf(out, fmt, args);
        va_end(args);
    }
    return 1;
}

static const char*
event_name(
    const struct ToriRSMapSpawns* spawns,
    int event)
{
    return event < 0 ? "-" : spawns->events.names[event];
}

int
TorirsPack_MapSpawnsCompare(
    const struct ToriRSMapSpawns* text,
    const struct ToriRSMapSpawns* index,
    FILE* out)
{
    int npc_diff = 0;
    int obj_diff = 0;
    int other = 0;

    assert(text);
    assert(index);
    assert(out);
    if( text->npc_count != index->npc_count )
        note(&other, out, "  npc rows: text %d, index %d\n", text->npc_count, index->npc_count);
    if( text->obj_count != index->obj_count )
        note(&other, out, "  obj rows: text %d, index %d\n", text->obj_count, index->obj_count);
    for( int i = 0; i < text->npc_count && i < index->npc_count; i++ )
    {
        const struct ToriRSServerMapNpcSpawn* a = &text->npcs[i];
        const struct ToriRSServerMapNpcSpawn* b = &index->npcs[i];

        if( a->npc_id != b->npc_id || a->x != b->x || a->z != b->z || a->level != b->level ||
            strcmp(event_name(text, a->event), event_name(index, b->event)) != 0 )
            note(&npc_diff, out, "  npc %d: text %d %d %d %d %s, index %d %d %d %d %s\n", i,
                 a->npc_id, a->x, a->z, a->level, event_name(text, a->event), b->npc_id, b->x, b->z,
                 b->level, event_name(index, b->event));
    }
    for( int i = 0; i < text->obj_count && i < index->obj_count; i++ )
    {
        const struct ToriRSServerMapObjSpawn* a = &text->objs[i];
        const struct ToriRSServerMapObjSpawn* b = &index->objs[i];

        if( a->obj_id != b->obj_id || a->count != b->count || a->x != b->x || a->z != b->z ||
            a->level != b->level )
            note(&obj_diff, out, "  obj %d: text %d x%d %d %d %d, index %d x%d %d %d %d\n", i,
                 a->obj_id, a->count, a->x, a->z, a->level, b->obj_id, b->count, b->x, b->z,
                 b->level);
    }
    if( text->events.count != index->events.count )
        note(&other, out, "  events: text %d, index %d\n", text->events.count,
             index->events.count);
    for( int e = 0; e < text->events.count && e < index->events.count; e++ )
    {
        if( strcmp(text->events.names[e], index->events.names[e]) != 0 )
            note(&other, out, "  event %d: text %s, index %s\n", e, text->events.names[e],
                 index->events.names[e]);
    }
    if( text->file_count != index->file_count )
        note(&other, out, "  files: text %d, index %d\n", text->file_count, index->file_count);
    for( int f = 0; f < text->file_count && f < index->file_count; f++ )
    {
        const struct ToriRSMapSpawnsFile* a = &text->files[f];
        const struct ToriRSMapSpawnsFile* b = &index->files[f];

        if( strcmp(a->path, b->path) != 0 ||
            a->npc_first != b->npc_first || a->npc_count != b->npc_count ||
            a->obj_first != b->obj_first || a->obj_count != b->obj_count )
            note(&other, out, "  file %d: text %s %u+%u %u+%u, index %s %u+%u %u+%u\n", f,
                 a->path, a->npc_first, a->npc_count, a->obj_first, a->obj_count, b->path, b->npc_first, b->npc_count, b->obj_first, b->obj_count);
    }
    if( text->suppression_rows != index->suppression_rows || text->suppressed != index->suppressed )
        note(&other, out, "  suppressions: text %u rows removing %u, index %u removing %u\n",
             text->suppression_rows, text->suppressed, index->suppression_rows,
             index->suppressed);
    if( npc_diff || obj_diff || other )
        fprintf(out, "  differences: %d npc row(s), %d obj row(s), %d other\n", npc_diff,
                obj_diff, other);
    return npc_diff + obj_diff + other;
}
