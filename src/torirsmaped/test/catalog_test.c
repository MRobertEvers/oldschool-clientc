/**
 * The asset catalog and the square atlas (torirsmaped/torirs_maped_catalog.h).
 *
 *   catalog_test <content-dir> <scratch-dir>
 *
 * Part A, over the real content tree, READ ONLY (the catalog API directly:
 * a ToriRSMapEd would take the tree's lock, which writes a file):
 *   - builds the index and prints how long it took, then refreshes with
 *     nothing changed and prints that;
 *   - every name in every pack/<rev>/<t>.pack and interfaces/<name>.compack
 *     is found by exact search with its id, and every name of every id table
 *     pack/<rev>/<type>.pack with the id RSCache_NameIdsLoad
 *     gives it;
 *   - the atlas holds every square on disk, the surface and a dungeon are
 *     claimed by the right world-map areas, the instance squares are not.
 *
 * Part B, a small tree written under <scratch-dir> in the content layout
 * (scripts/<feature>/<world>/, the lists naming every file), through the
 * embedded server and the client binding: CATALOG_QUERY paging and filters,
 * CATALOG_RECORD provenance (a record stated once, whole, in its listed file),
 * CATALOG_SQUARES, and the atlas broadcast after DOC_CREATE and Save.
 *
 * Part C, the same tree through the API: an edited record file, a new square
 * and a deleted one are each picked up by the mtime refresh, and only they
 * are re-parsed.
 *
 * Part D, the same tree through the API: ToriRSMapEdCatalog_RefreshPaths, what
 * a save calls with the files it wrote -- a saved square's loc count (even at
 * the same size and mtime), a new square, a deleted one, a spawn file, a
 * record file, a new world, and a sweep in flight -- each for one stat.
 */

#include "editor/test/editor_test_lists.h"
#include "editor/editor_host.h"
#include "editor/editor_records.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_catalog.h"
#include "rscache_nameids.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <utime.h>

static void tree_path(const char* content, const char* rel, char* out, size_t out_size);

/** The real tree's m50_50.spawn, the file its revision's spawn.packsources
 *  names (build_scratch): copied into the scratch tree, and copied back by
 *  part D. */
static char g_tree_spawn[512];

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s\n", what);
        g_failures++;
    }
}

static char*
slurp(
    const char* path,
    size_t* out_size)
{
    FILE* f = fopen(path, "rb");
    long size;
    char* data;
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc((size_t)size + 1);
    if( !data || fread(data, 1, (size_t)size, f) != (size_t)size )
    {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    data[size] = '\0';
    *out_size = (size_t)size;
    return data;
}

static int
write_text(
    const char* path,
    const char* text)
{
    FILE* f = fopen(path, "wb");
    if( !f )
        return 0;
    fputs(text, f);
    fclose(f);
    return 1;
}

static int
copy_file(
    const char* from,
    const char* to)
{
    size_t size;
    char* data = slurp(from, &size);
    FILE* f;
    if( !data )
        return 0;
    f = fopen(to, "wb");
    if( !f )
    {
        free(data);
        return 0;
    }
    fwrite(data, 1, size, f);
    fclose(f);
    free(data);
    return 1;
}

/** Every records file `list` (a .packsources under `content`) names, in list
 *  order, one after another into `to`: a revision's records of one type, as
 *  one file. 0 when the list or a file it names does not read. */
static int
copy_listed(
    const char* content,
    const char* list,
    const char* to)
{
    char path[1024];
    size_t size;
    char* text;
    char* line;
    FILE* f;
    int ok = 1;

    snprintf(path, sizeof(path), "%s/%s", content, list);
    text = slurp(path, &size);
    if( !text )
        return 0;
    f = fopen(to, "wb");
    if( !f )
    {
        free(text);
        return 0;
    }
    for( line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n") )
    {
        size_t length;
        char* records;

        if( line[0] == '\0' || strncmp(line, "//", 2) == 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", content, line);
        records = slurp(path, &length);
        if( !records )
        {
            ok = 0;
            continue;
        }
        fwrite(records, 1, length, f);
        if( length > 0 && records[length - 1] != '\n' )
            fputc('\n', f);
        free(records);
    }
    fclose(f);
    free(text);
    return ok;
}

static void
make_dirs(const char* path)
{
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
    {
        if( *p == '/' )
        {
            *p = '\0';
            mkdir(buf, 0755);
            *p = '/';
        }
    }
    mkdir(buf, 0755);
}

/* ------------------------------------------------------------------ */
/* Part A                                                              */
/* ------------------------------------------------------------------ */

/** The kind a pack table's names belong to — written out again here, not
 *  borrowed from the catalog, so a wrong mapping there fails here. */
static uint32_t
pack_table_kind(const char* stem)
{
    static const struct
    {
        const char* table;
        uint32_t kind;
    } tables[] = {
        { "0_animations", TORIRSMAPED_CATALOG_FRAMESET },
        { "1_skeletons", TORIRSMAPED_CATALOG_SKELETON },
        { "3_interfaces", TORIRSMAPED_CATALOG_INTERFACE },
        { "4_soundeffects", TORIRSMAPED_CATALOG_SYNTH },
        { "5_maps", TORIRSMAPED_CATALOG_SQUARE },
        { "6_musictracks", TORIRSMAPED_CATALOG_SONG },
        { "7_models", TORIRSMAPED_CATALOG_MODEL },
        { "8_sprites", TORIRSMAPED_CATALOG_SPRITE },
        { "9_textures", TORIRSMAPED_CATALOG_TEXTURE },
        { "11_musicjingles", TORIRSMAPED_CATALOG_JINGLE },
        { "12_clientscripts", TORIRSMAPED_CATALOG_CS2 },
        { "13_fonts", TORIRSMAPED_CATALOG_FONT },
        { "category", TORIRSMAPED_CATALOG_CATEGORY },
        { "stat", TORIRSMAPED_CATALOG_STAT },
    };
    for( size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++ )
    {
        if( strcmp(tables[i].table, stem) == 0 )
            return tables[i].kind;
    }
    return TORIRSMAPED_CATALOG_PACK;
}

static int
config_kind(const char* name)
{
    for( uint32_t kind = TORIRSMAPED_CATALOG_LOC; kind <= TORIRSMAPED_CATALOG_MAPELEMENT; kind++ )
    {
        if( strcmp(ToriRSMapEdCatalog_KindName(kind), name) == 0 )
            return (int)kind;
    }
    return -1;
}

struct name_tally
{
    long names;
    long missing;
    long files;
};

/** Exact-search every `id=name` line of one file under `kind`, the name
 *  given `prefix` ("bank:" for an interface's components). */
static void
check_names_in(
    struct ToriRSMapEdCatalog* catalog,
    const char* path,
    uint32_t kind,
    const char* prefix,
    struct name_tally* tally)
{
    size_t size;
    char* text = slurp(path, &size);
    char* p;
    int records[64];

    if( !text )
    {
        check(0, "a pack file could be read");
        return;
    }
    tally->files++;
    for( p = text; *p; )
    {
        char* nl = strchr(p, '\n');
        char* eq;
        char* end;
        if( nl )
            *nl = '\0';
        eq = strchr(p, '=');
        if( p[0] != '/' && eq && eq > p )
        {
            char* digits = p;
            long id;
            int ok = 1;
            if( *digits == '-' )
                digits++;
            for( char* c = digits; c < eq; c++ )
                ok &= *c >= '0' && *c <= '9';
            end = eq + 1;
            while( *end && *end != ' ' && *end != '\t' && *end != '\r' )
                end++;
            if( ok && end > eq + 1 )
            {
                char name[512];
                int found = 0;
                int count;
                id = strtol(p, NULL, 10);
                snprintf(name, sizeof(name), "%s%.*s", prefix, (int)(end - (eq + 1)), eq + 1);
                count = ToriRSMapEdCatalog_Query(
                    catalog, kind, name, TORIRSMAPED_CATALOG_EXACT, records, 64);
                for( int i = 0; i < count && i < 64 && !found; i++ )
                {
                    struct ToriRSMapEdCatalogEntry entry;
                    ToriRSMapEdCatalog_Entry(catalog, records[i], &entry);
                    found = entry.kind == kind && strcmp(entry.name, name) == 0 && entry.id == id;
                }
                tally->names++;
                if( !found )
                {
                    if( tally->missing < 10 )
                        fprintf(stderr, "FAIL: %s: %s %s (id %ld) not found by exact search\n",
                            path, ToriRSMapEdCatalog_KindName(kind), name, id);
                    tally->missing++;
                }
            }
        }
        p = nl ? nl + 1 : p + strlen(p);
    }
    free(text);
}

/** Exact-search every name of the tree's id table pack/<rev>/<ns>.pack under `kind`,
 *  with the id the one rule gives it (RSCache_NameIdsLoad). */
static void
check_table_names(
    struct ToriRSMapEdCatalog* catalog,
    const char* content,
    const char* ns,
    uint32_t kind,
    struct name_tally* tally)
{
    struct RSCache_NameIds ids;
    char err[512];
    char line[1024];
    int records[64];

    snprintf(line, sizeof(line), "%s.pack loads", ns);
    check(RSCache_NameIdsLoad(content, ns, &ids, err, (int)sizeof(err)), line);
    tally->files++;
    for( int r = 0; r < ids.count; r++ )
    {
        const struct RSCache_NameId* row = &ids.rows[r];
        int found = 0;
        int count;

        count = ToriRSMapEdCatalog_Query(catalog, kind, row->name, TORIRSMAPED_CATALOG_EXACT, records, 64);
        for( int i = 0; i < count && i < 64 && !found; i++ )
        {
            struct ToriRSMapEdCatalogEntry entry;
            ToriRSMapEdCatalog_Entry(catalog, records[i], &entry);
            found = entry.kind == kind && strcmp(entry.name, row->name) == 0 && entry.id == (int)row->id;
        }
        tally->names++;
        if( !found )
        {
            if( tally->missing < 10 )
                fprintf(stderr, "FAIL: %s.pack: %s (id %u) not found by exact search\n", ns, row->name,
                    row->id);
            tally->missing++;
        }
    }
    RSCache_NameIdsFree(&ids);
}

static int
ends_with(
    const char* s,
    const char* suffix)
{
    size_t a = strlen(s);
    size_t b = strlen(suffix);
    return a >= b && strcmp(s + a - b, suffix) == 0;
}

static void
check_every_pack_name(
    struct ToriRSMapEdCatalog* catalog,
    const char* content)
{
    struct name_tally packs = { 0, 0, 0 };
    struct name_tally tables = { 0, 0, 0 };
    struct name_tally ifaces = { 0, 0, 0 };
    char dir_path[1024];
    DIR* dir;
    struct dirent* entry;
    char line[256];

    /* The tree's own revision folder, pack/<rev>/: there is no pack/ root. */
    check(RSCache_TreePackDir(content, dir_path, sizeof(dir_path)), "the tree names its revision");
    dir = opendir(dir_path);
    check(dir != NULL, "pack/<rev>/ opens");
    while( dir && (entry = readdir(dir)) != NULL )
    {
        char path[2048];
        char stem[256];
        snprintf(path, sizeof(path), "%s/%s", dir_path, entry->d_name);
        if( ends_with(entry->d_name, ".pack") )
        {
            snprintf(stem, sizeof(stem), "%.*s", (int)(strlen(entry->d_name) - 5), entry->d_name);
            /* The layout the revision's pack revconfig generates beside its
             * sources (the catalog does not list them either). */
            if( strchr(stem, '.') || strcmp(stem, "24_gamevals") == 0 || strcmp(stem, "32_server") == 0
                || strcmp(stem, "33_scripts") == 0 || strcmp(stem, "34_mapspawns") == 0 )
                continue;
            /* A config type's id table: every name, pinned and bare, with
             * the id the one rule gives it. */
            if( config_kind(stem) >= 0 )
                check_table_names(catalog, content, stem, (uint32_t)config_kind(stem), &tables);
            else
                check_names_in(catalog, path, pack_table_kind(stem), "", &packs);
        }
    }
    if( dir )
        closedir(dir);

    /* The tree revision's interfaces, interfaces/<rev>/ (what the catalog
     * lists); the few at the top of interfaces/ no pack line names. */
    tree_path(content, "interfaces/x", dir_path, sizeof(dir_path));
    dir_path[strlen(dir_path) - 2] = '\0';
    dir = opendir(dir_path);
    check(dir != NULL, "interfaces/<rev>/ opens");
    while( dir && (entry = readdir(dir)) != NULL )
    {
        char path[2048];
        char prefix[256];
        if( !ends_with(entry->d_name, ".compack") )
            continue;
        snprintf(prefix, sizeof(prefix), "%.*s:", (int)(strlen(entry->d_name) - 8), entry->d_name);
        snprintf(path, sizeof(path), "%s/%s", dir_path, entry->d_name);
        check_names_in(catalog, path, TORIRSMAPED_CATALOG_COMPONENT, prefix, &ifaces);
    }
    if( dir )
        closedir(dir);

    printf("catalog: exact search found %ld/%ld names in %ld pack/<rev>/*.pack, %ld/%ld in %ld "
           "id tables, %ld/%ld components in %ld interfaces\n",
        packs.names - packs.missing, packs.names, packs.files, tables.names - tables.missing,
        tables.names, tables.files, ifaces.names - ifaces.missing, ifaces.names, ifaces.files);
    snprintf(line, sizeof(line), "every name in pack/<rev>/*.pack is found (%ld missing)", packs.missing);
    check(packs.missing == 0 && packs.names > 10000, line);
    snprintf(line, sizeof(line), "every name of every id table pack/<rev>/<type>.pack is found with its id (%ld missing)",
        tables.missing);
    check(tables.missing == 0 && tables.names > 100000, line);
    snprintf(line, sizeof(line), "every interface component is found (%ld missing)", ifaces.missing);
    check(ifaces.missing == 0 && ifaces.names > 10000, line);
}

static int
count_files(
    const char* dir_path,
    const char* suffix)
{
    DIR* dir = opendir(dir_path);
    struct dirent* entry;
    int count = 0;
    if( !dir )
        return 0;
    while( (entry = readdir(dir)) != NULL )
        count += ends_with(entry->d_name, suffix);
    closedir(dir);
    return count;
}

static int
first_record(
    struct ToriRSMapEdCatalog* catalog,
    uint32_t kind,
    const char* filter,
    uint32_t flags)
{
    int record = -1;
    int count = ToriRSMapEdCatalog_Query(catalog, kind, filter, flags, &record, 1);
    return count > 0 ? record : -1;
}

/** `key=` as npc `name`'s block in its one listed file states it ("" when it
 *  does not): read from the file itself, not through the catalog. */
static void
block_value(
    const char* content,
    const char* name,
    const char* key,
    char* out,
    size_t out_size)
{
    struct Editor_RecordsPlace home;
    char path[1024];
    char header[256];
    size_t size;
    size_t key_len = strlen(key);
    char* text;
    int inside = 0;

    out[0] = '\0';
    memset(&home, 0, sizeof(home));
    if( !Editor_RecordsBase(content, Editor_RecordsType("npc", 3), name, &home) )
        return;
    snprintf(path, sizeof(path), "%s/%s", content, home.rel);
    text = slurp(path, &size);
    if( !text )
        return;
    snprintf(header, sizeof(header), "[%s]", name);
    for( char* line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n") )
    {
        if( line[0] == '[' )
            inside = strcmp(line, header) == 0;
        else if( inside && strncmp(line, key, key_len) == 0 && line[key_len] == '=' )
            snprintf(out, out_size, "%s", line + key_len + 1);
    }
    free(text);
}

/** The record view of npc `name` is its block and nothing else: no source
 *  is a stats or combat ledger (deleted 2026-12-17), and `key`
 *  is the block's value, from the block. */
static void
check_view_is_block(
    struct ToriRSMapEdCatalog* catalog,
    const char* content,
    const char* name,
    const char* key)
{
    struct ToriRSMapEdBuf request;
    struct ToriRSMapEdBuf answer;
    struct ToriRSMapEdReader reader;
    struct Editor_RecordsPlace home;
    char text[512];
    char want[512];
    char got[4096] = "";
    char got_source[512] = "";
    char line[1024];
    char paths[64][512];
    uint32_t status;
    uint32_t count;
    int saw_ledger = 0;

    memset(&home, 0, sizeof(home));
    check(Editor_RecordsBase(content, Editor_RecordsType("npc", 3), name, &home), "the lists name the npc's home");
    block_value(content, name, key, want, sizeof(want));
    snprintf(line, sizeof(line), "%s's block states %s", name, key);
    check(want[0] != '\0', line);
    memset(&request, 0, sizeof(request));
    memset(&answer, 0, sizeof(answer));
    ToriRSMapEd_PutU32(&request, TORIRSMAPED_CATALOG_NPC);
    ToriRSMapEd_PutU32(&request, (uint32_t)-1);
    ToriRSMapEd_PutString(&request, name);
    check(ToriRSMapEdCatalog_HandleRecord(catalog, ToriRSMapEd_BufPeek(&request),
              (uint32_t)ToriRSMapEd_BufAvailable(&request), &answer),
        "CATALOG_RECORD decodes its request");
    ToriRSMapEd_ReaderInit(&reader, ToriRSMapEd_BufPeek(&answer), (uint32_t)ToriRSMapEd_BufAvailable(&answer));
    status = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetU32(&reader); /* kind */
    ToriRSMapEd_GetU32(&reader); /* id */
    ToriRSMapEd_GetString(&reader, text, sizeof(text));
    ToriRSMapEd_GetString(&reader, text, sizeof(text));
    ToriRSMapEd_GetU32(&reader); /* provenance */
    count = ToriRSMapEd_GetU32(&reader);
    for( uint32_t i = 0; i < count && i < 64; i++ )
    {
        ToriRSMapEd_GetString(&reader, paths[i], sizeof(paths[i]));
        ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetU32(&reader);
        /* The deleted ledgers' folders, in halves (tools/check_old_paths.py). */
        saw_ledger |= strncmp(paths[i], "npc_" "stats/", 10) == 0 || strncmp(paths[i], "npc_" "combat/", 11) == 0;
    }
    count = ToriRSMapEd_GetU32(&reader);
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        char k[128];
        char value[4096];
        uint32_t source;
        ToriRSMapEd_GetString(&reader, k, sizeof(k));
        ToriRSMapEd_GetString(&reader, value, sizeof(value));
        source = ToriRSMapEd_GetU32(&reader);
        if( strcmp(k, key) == 0 && source < 64 )
        {
            snprintf(got, sizeof(got), "%s", value);
            snprintf(got_source, sizeof(got_source), "%s", paths[source]);
        }
    }
    check(status == EDITOR_HOST_OK && ToriRSMapEd_ReaderDone(&reader), "the record answers whole");
    snprintf(line, sizeof(line), "%s: no stats or combat ledger is a source of its view", name);
    check(!saw_ledger, line);
    snprintf(line, sizeof(line), "%s: %s=%s, the block's (%s), from %s (its home %s)", name, key, got, want,
        got_source, home.rel);
    printf("catalog: %s\n", line);
    check(strcmp(got, want) == 0 && strcmp(got_source, home.rel) == 0, line);
    ToriRSMapEd_BufFree(&request);
    ToriRSMapEd_BufFree(&answer);
}

static void
part_a(const char* content)
{
    struct ToriRSMapEdCatalog* catalog = ToriRSMapEdCatalog_Create(content);
    struct ToriRSMapEdCatalogStats stats;
    struct ToriRSMapEdCatalogSquare square;
    char path[1024];
    char value[256];
    int squares_on_disk;
    int record;
    int unmapped = 0;
    int records[8];
    int total;
    clock_t start;

    ToriRSMapEdCatalog_Refresh(catalog, 1, &stats);
    printf("catalog: index built in %.0f ms (scan %.0f, parse %.0f, merge %.0f): %d sources, "
           "%d records, %d squares\n",
        stats.scan_ms + stats.parse_ms + stats.merge_ms, stats.scan_ms, stats.parse_ms,
        stats.merge_ms, stats.sources, stats.records, stats.squares);
    check(stats.records > 300000, "the index holds the tree's records");

    ToriRSMapEdCatalog_Refresh(catalog, 1, &stats);
    printf("catalog: refresh with nothing changed: %.0f ms (scan %.0f), %d parsed, %d removed\n",
        stats.scan_ms + stats.parse_ms + stats.merge_ms, stats.scan_ms, stats.parsed, stats.removed);
    check(stats.parsed == 0 && stats.removed == 0, "an unchanged tree re-parses nothing");
    check(ToriRSMapEdCatalog_Refresh(catalog, 0, NULL) == 0, "a query inside the interval does not re-stat");
    /* 160,000 queries follow; none of them should re-stat the tree */
    ToriRSMapEdCatalog_SetRefreshInterval(catalog, 3600);

    check_every_pack_name(catalog, content);

    /* the atlas */
    /* The tree's own squares, maps/<rev>/ (first seen), and every world's
     * maps/<world>/. Squares at the top of maps/ no pack names are not the
     * tree's and not listed. */
    tree_path(content, "maps/x", path, sizeof(path));
    path[strlen(path) - 2] = '\0';
    squares_on_disk = count_files(path, ".jm2");
    snprintf(path, sizeof(path), "%s/maps", content);
    {
        DIR* dir;
        struct dirent* entry;
        /* Every world's own squares: maps/<world>, a folder whose name is
         * not a square's (maps/m50_50/ holds a square's parts). */
        dir = opendir(path);
        while( dir && (entry = readdir(dir)) != NULL )
        {
            char world[2048];
            int x;
            int z;
            int used = 0;
            if( entry->d_name[0] == '.' || strchr(entry->d_name, '.') )
                continue;
            if( sscanf(entry->d_name, "m%d_%d%n", &x, &z, &used) == 2 && entry->d_name[used] == '\0' )
                continue;
            snprintf(world, sizeof(world), "%s/maps/%s", content, entry->d_name);
            {
                char tree_maps[2048];

                tree_path(content, "maps/x", tree_maps, sizeof(tree_maps));
                tree_maps[strlen(tree_maps) - 2] = '\0';
                if( strcmp(world, tree_maps) == 0 )
                    continue; /* counted above */
            }
            squares_on_disk += count_files(world, ".jm2");
        }
        if( dir )
            closedir(dir);
    }
    printf("catalog: atlas %d squares, %d .jm2 on disk\n", ToriRSMapEdCatalog_SquareCount(catalog),
        squares_on_disk);
    check(ToriRSMapEdCatalog_SquareCount(catalog) == squares_on_disk,
        "the atlas has a row for every .jm2 in maps/ and every world's");

    check(ToriRSMapEdCatalog_Square(catalog, "m50_50", &square), "m50_50 is in the atlas");
    check(strcmp(square.area, "main") == 0, "m50_50 is claimed by the surface");
    check(square.rgb != 0, "m50_50 has a thumbnail colour");
    check((square.flags & TORIRSMAPED_SQUARE_HAS_LOCS) != 0, "m50_50 places locs");
    check(square.spawn_count > 0, "m50_50 has spawns");
    check(strcmp(square.storage, "maps") == 0, "m50_50 lives in maps/");
    printf("catalog: m50_50 area=%s rgb=%06X spawns=%d\n", square.area, square.rgb, square.spawn_count);

    check(ToriRSMapEdCatalog_Square(catalog, "m27_83", &square), "m27_83 is in the atlas");
    check(strcmp(square.area, "ancient_cavern") == 0, "m27_83 is the Ancient Cavern");
    printf("catalog: m27_83 area=%s (%d claiming)\n", square.area, square.area_count);

    record = -1;
    {
        DIR* dir;
        struct dirent* entry;
        tree_path(content, "maps/x", path, sizeof(path));
        path[strlen(path) - 2] = '\0';
        dir = opendir(path);
        while( dir && (entry = readdir(dir)) != NULL )
        {
            char key[64];
            if( !ends_with(entry->d_name, ".jm2") )
                continue;
            snprintf(key, sizeof(key), "%.*s", (int)(strlen(entry->d_name) - 4), entry->d_name);
            if( ToriRSMapEdCatalog_Square(catalog, key, &square) && strcmp(square.area, "none") == 0 )
                unmapped++;
        }
        if( dir )
            closedir(dir);
    }
    printf("catalog: %d squares claimed by no world-map area (the Unmapped tab)\n", unmapped);
    check(unmapped > 0 && unmapped < squares_on_disk / 2, "instance squares are unmapped, most are not");

    snprintf(path, sizeof(path), "maps/torirs_extras/m16_101");
    if( ToriRSMapEdCatalog_Square(catalog, path, &square) )
        check(strcmp(square.storage, "maps/torirs_extras") == 0, "a world's square keeps its storage");

    /* queries the panel makes */
    start = clock();
    total = ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_ANY, "door", 0, records, 8);
    printf("catalog: substring \"door\" over every kind: %d matches in %.1f ms\n", total,
        (double)(clock() - start) * 1000.0 / CLOCKS_PER_SEC);
    check(total > 100, "a substring search over every kind finds doors");
    total = ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_LOC, "op=Open", 0, records, 8);
    check(total > 100, "op=Open finds locs by any op slot");
    record = first_record(catalog, TORIRSMAPED_CATALOG_NPC, "Tool Leprechaun", TORIRSMAPED_CATALOG_EXACT);
    check(record >= 0, "an exact display name finds the npc");
    if( record >= 0 )
    {
        struct ToriRSMapEdCatalogEntry entry;
        ToriRSMapEdCatalog_Entry(catalog, record, &entry);
        check(strcmp(entry.name, "farming_tools_leprechaun") == 0, "the display name names the right npc");
        check(ToriRSMapEdCatalog_Field(catalog, record, "op1", value, sizeof(value))
                  && strcmp(value, "Talk-to") == 0,
            "the npc's op1 is summarised");
        check(ToriRSMapEdCatalog_Field(catalog, record, "dialogue", value, sizeof(value)),
            "an npc with an [opnpc1] script has dialogue");
    }
    total = ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_NPC, "dialogue=yes", 0, records, 8);
    check(total > 500, "dialogue=yes finds the npcs with a Talk-to script");
    total = ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_LOC, "multivar=varp_mcannon", 0, records, 8);
    check(total > 0, "multivar= finds the multiloc shells a var drives");
    record = first_record(catalog, TORIRSMAPED_CATALOG_VARP, "varp_mcannon", TORIRSMAPED_CATALOG_EXACT);
    check(record >= 0 && ToriRSMapEdCatalog_Field(catalog, record, "users", value, sizeof(value))
              && atoi(value) > 0,
        "a varp knows the multi shells that read it");
    total = ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_TRIGGER, "subject=farming_tools_leprechaun", 0, records, 8);
    check(total > 0, "trigger headers are found by subject");
    total = ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_SQUARE, "area=ancient_cavern", 0, records, 8);
    check(total > 0, "squares are found by area");
    total = ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_CS2, "kind=proc", 0, records, 8);
    check(total > 1000, "cs2 headers are found by kind");

    /* the record view over the real tree, by its indexed offset: the record
     * is whole in the one listed file that states it */
    {
        struct ToriRSMapEdBuf request;
        struct ToriRSMapEdBuf answer;
        struct ToriRSMapEdReader reader;
        struct Editor_RecordsPlace home;
        char text[512];
        char op1_source[512];
        uint32_t status;
        uint32_t count;
        int saw_home = 0;
        int op1_ok = 0;
        char paths[64][512];

        memset(&home, 0, sizeof(home));
        check(Editor_RecordsBase(content, Editor_RecordsType("npc", 3), "farming_tools_leprechaun", &home),
            "the lists name the leprechaun's home");
        memset(&request, 0, sizeof(request));
        memset(&answer, 0, sizeof(answer));
        ToriRSMapEd_PutU32(&request, TORIRSMAPED_CATALOG_NPC);
        ToriRSMapEd_PutU32(&request, (uint32_t)-1);
        ToriRSMapEd_PutString(&request, "farming_tools_leprechaun");
        start = clock();
        check(ToriRSMapEdCatalog_HandleRecord(catalog, ToriRSMapEd_BufPeek(&request),
                  (uint32_t)ToriRSMapEd_BufAvailable(&request), &answer),
            "CATALOG_RECORD decodes its request");
        ToriRSMapEd_ReaderInit(&reader, ToriRSMapEd_BufPeek(&answer), (uint32_t)ToriRSMapEd_BufAvailable(&answer));
        status = ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetU32(&reader); /* kind */
        ToriRSMapEd_GetU32(&reader); /* id */
        ToriRSMapEd_GetString(&reader, text, sizeof(text));
        ToriRSMapEd_GetString(&reader, text, sizeof(text));
        ToriRSMapEd_GetU32(&reader); /* provenance */
        count = ToriRSMapEd_GetU32(&reader);
        for( uint32_t i = 0; i < count && i < 64; i++ )
        {
            uint32_t prov;
            ToriRSMapEd_GetString(&reader, paths[i], sizeof(paths[i]));
            prov = ToriRSMapEd_GetU32(&reader);
            ToriRSMapEd_GetU32(&reader);
            (void)prov;
            saw_home |= strcmp(paths[i], home.rel) == 0;
        }
        count = ToriRSMapEd_GetU32(&reader);
        for( uint32_t i = 0; i < count && !reader.bad; i++ )
        {
            char key[128];
            char value[4096];
            uint32_t source;
            /* A field is (key, value, source): a record is stated once. */
            ToriRSMapEd_GetString(&reader, key, sizeof(key));
            ToriRSMapEd_GetString(&reader, value, sizeof(value));
            source = ToriRSMapEd_GetU32(&reader);
            if( strcmp(key, "op1") == 0 && source < 64 )
            {
                snprintf(op1_source, sizeof(op1_source), "%s", paths[source]);
                op1_ok = strcmp(value, "Talk-to") == 0 && strcmp(op1_source, home.rel) == 0;
            }
        }
        printf("catalog: record farming_tools_leprechaun: %u fields in %.1f ms\n", count,
            (double)(clock() - start) * 1000.0 / CLOCKS_PER_SEC);
        check(status == EDITOR_HOST_OK && ToriRSMapEd_ReaderDone(&reader), "the record answers whole");
        check(op1_ok, "op1 is read back from the record's home at its offset, provenanced to it");
        check(saw_home, "its home (the listed file stating it) is one of its sources");
        ToriRSMapEd_BufFree(&request);
        ToriRSMapEd_BufFree(&answer);
    }
    /* The view is the block alone: the ToA boss's npc_stats ledger says
     * hitpoints 400, its record 9702, and the record is what the build reads. */
    check_view_is_block(catalog, content, "akkha_spawn", "hitpoints");
    check_view_is_block(catalog, content, "farming_tools_leprechaun", "op1");

    ToriRSMapEdCatalog_Free(catalog);
}

/* ------------------------------------------------------------------ */
/* Parts B and C                                                       */
/* ------------------------------------------------------------------ */

/* The test feature's locs, whole: every field of a record in its one file. */
static const char* k_test_loc =
    "// test locs\n"
    "[test_door]\n"
    "name=Test door\n"
    "op1=Open\n"
    "op2=default\n"
    "category=door_cat\n"
    "width=1\n"
    "\n"
    "[test_switch]\n"
    "name=Test switch\n"
    "multivarbit=varb9000_test_state\n"
    "multiloc1=test_door\n"
    "multiloc2=-1\n";

/** `<content>/<rel>` of the real tree, with a Jagex asset kind's folder
 *  (`maps/`, `worldmap/areas/`, `interfaces/`) replaced by the tree
 *  revision's, `maps/<rev>/`: assets are filed by the first cache they
 *  appeared in (docs/PACK_REVCONFIG.md, "First seen"). */
static void
tree_path(
    const char* content,
    const char* rel,
    char* out,
    size_t out_size)
{
    static const char* const kinds[] = { "maps/", "worldmap/areas/", "interfaces/" };
    char rev[128];
    struct stat st;

    snprintf(out, out_size, "%s/%s", content, rel);
    if( !RSCache_TreeRev(content, rev, sizeof(rev)) )
        return;
    for( size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++ )
    {
        size_t length = strlen(kinds[i]);
        char dir[1024];

        if( strncmp(rel, kinds[i], length) != 0 )
            continue;
        snprintf(dir, sizeof(dir), "%s/%.*s/%s", content, (int)(length - 1), kinds[i], rev);
        if( stat(dir, &st) == 0 && S_ISDIR(st.st_mode) )
            snprintf(out, out_size, "%s/%s", dir, rel + length);
        return;
    }
}

static int
build_scratch(
    const char* content,
    const char* root)
{
    char path[1024];
    char from[1024];
    /* The floors' records are every file pack/osrs243/underlay and
     * overlay.packsources name, copied below as one
     * scripts/floors/t/floors.<type>. */
    static const char* const floors[] = { "underlay", "overlay" };
    static const char* const copies[] = {
        "pack/osrs243/underlay.pack", "pack/osrs243/overlay.pack", "maps/m50_50.jm2",
        "maps/m50_50.jl2",
        "worldmap/areas/details.wma", "worldmap/areas/compositemap.wmc",
    };
    /* The revision t's own feature folders (the area, then the world): its
     * generated spawns are scripts/areas/world/t/. */
    static const char* const dirs[] = {
        "maps", "worldmap/areas", "pack/t", "scripts/floors/t", "scripts/areas/world/t", "scripts/test_area/t",
        "maps/testworld",
    };
    int ok = 1;

    for( size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++ )
    {
        snprintf(path, sizeof(path), "%s/%s", root, dirs[i]);
        make_dirs(path);
    }
    for( size_t i = 0; i < sizeof(copies) / sizeof(copies[0]); i++ )
    {
        tree_path(content, copies[i], from, sizeof(from));
        /* The tree's tables are its revision's; the scratch's are its own,
         * pack/t/. */
        if( strncmp(copies[i], "pack/osrs243/", 13) == 0 )
            snprintf(path, sizeof(path), "%s/pack/t/%s", root, copies[i] + 13);
        else
            snprintf(path, sizeof(path), "%s/%s", root, copies[i]);
        ok &= copy_file(from, path);
    }
    for( size_t i = 0; i < sizeof(floors) / sizeof(floors[0]); i++ )
    {
        snprintf(from, sizeof(from), "pack/osrs243/%s.packsources", floors[i]);
        snprintf(path, sizeof(path), "%s/scripts/floors/t/floors.%s", root, floors[i]);
        ok &= copy_listed(content, from, path);
    }
    /* The square's generated spawns: the file osrs243's spawn list names. */
    {
        size_t size;
        char* text;

        snprintf(path, sizeof(path), "%s/pack/osrs243/spawn.packsources", content);
        text = slurp(path, &size);
        g_tree_spawn[0] = '\0';
        for( char* line = text ? strtok(text, "\r\n") : NULL; line; line = strtok(NULL, "\r\n") )
        {
            size_t const length = strlen(line);
            if( length > 13 && strcmp(line + length - 13, "/m50_50.spawn") == 0 && line[0] != '/' )
                snprintf(g_tree_spawn, sizeof(g_tree_spawn), "%s", line);
        }
        free(text);
        check(g_tree_spawn[0] != '\0', "osrs243's spawn list names an m50_50.spawn");
        snprintf(from, sizeof(from), "%s/%s", content, g_tree_spawn);
        snprintf(path, sizeof(path), "%s/scripts/areas/world/t/m50_50.spawn", root);
        ok &= copy_file(from, path);
    }
    /* The scratch names its revision, t: its tables are in pack/t/. The stat
     * table is the real tree's (its pack/<rev>/stat.pack). */
    {
        char tree_pack[900];

        check(RSCache_TreePackDir(content, tree_pack, sizeof(tree_pack)), "the content names its revision");
        snprintf(from, sizeof(from), "%s/stat.pack", tree_pack);
        snprintf(path, sizeof(path), "%s/pack/t/stat.pack", root);
        ok &= copy_file(from, path);
        snprintf(path, sizeof(path), "%s/meta.ini", root);
        ok &= write_text(path, "[cache]\nrev_name = t\n\n[worlds]\nlist = t\n");
    }
#define WRITE(rel, text)                                                                           \
    do                                                                                             \
    {                                                                                              \
        snprintf(path, sizeof(path), "%s/%s", root, rel);                                          \
        ok &= write_text(path, text);                                                              \
    } while( 0 )
    WRITE("scripts/test_area/t/test.loc", k_test_loc);
    WRITE("pack/t/loc.pack", "0=test_door\n1=test_switch\n");
    WRITE("scripts/test_area/t/test.npc", "[test_guide]\nname=Guide\nop1=Talk-to\n");
    WRITE("pack/t/npc.pack", "0=test_guide\n");
    WRITE("scripts/test_area/t/test.varbit", "[varb9000_test_state]\nbasevar=varp1_x\nstartbit=0\nendbit=1\n");
    WRITE("pack/t/varbit.pack", "9000=varb9000_test_state\n");
    WRITE("scripts/test_area/t/test.rs2",
        "[opnpc1,test_guide]\n~chatnpc(\"hi\");\n\n[oploc1,test_door]\n~open();\n");
    /* Its lists name every file it holds: the catalog takes a record file,
     * a script or a spawn file only when a list does (editor/editor_records.h,
     * the scripts' and spawns' lists). */
    WRITE("pack/t/script.packsources", "// t\nscripts/test_area/t/test.rs2\n");
    WRITE("pack/t/spawn.packsources", "// t\nscripts/areas/world/t/m50_50.spawn\n");
#undef WRITE
    ok &= editor_test_lists_write(root, "t") > 0;
    return ok;
}

static const struct EditorHost_CatalogField*
row_field(
    const struct EditorHost_CatalogRow* row,
    const char* key)
{
    for( int i = 0; i < row->field_count; i++ )
    {
        if( strcmp(row->fields[i].key, key) == 0 )
            return &row->fields[i];
    }
    return NULL;
}

static const struct EditorHost_CatalogRecordField*
record_field(
    const struct EditorHost_CatalogRecord* record,
    const char* key)
{
    for( int i = 0; i < record->field_count; i++ )
    {
        if( strcmp(record->fields[i].key, key) == 0 )
            return &record->fields[i];
    }
    return NULL;
}

static const struct EditorHost_CatalogSquare*
atlas_square(
    const struct EditorHost_CatalogSquares* atlas,
    int x,
    int z,
    const char* storage)
{
    for( int i = 0; i < atlas->square_count; i++ )
    {
        const struct EditorHost_CatalogSquare* sq = &atlas->squares[i];
        if( sq->map_x == x && sq->map_z == z && strcmp(atlas->storages[sq->storage], storage) == 0 )
            return sq;
    }
    return NULL;
}

static void
part_b(const char* root)
{
    struct EditorHost host;
    struct EditorHost_CatalogPage page;
    struct EditorHost_CatalogRecord record;
    struct EditorHost_CatalogSquares atlas;
    struct EditorHostMapEdFacts sink;
    struct EditorHost_DocCreate create;
    const struct EditorHost_CatalogSquare* sq;
    char first_name[128];

    memset(&host, 0, sizeof(host));
    memset(&sink, 0, sizeof(sink));
    if( !Editor_HostOpenMapEdEmbed(&host, root, NULL) )
    {
        check(0, "the embedded server opens the scratch tree");
        return;
    }
    check((Editor_HostMapEdCapabilities(&host) & TORIRSMAPED_CAP_CATALOG) != 0,
        "FACT_HELLO advertises the catalog");

    /* paging */
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_LOC, "", 0, 0, 1, &page) == EDITOR_HOST_OK,
        "CATALOG_QUERY answers");
    check(page.total == 2 && page.row_count == 1, "page 0 of size 1 holds one of the two locs");
    snprintf(first_name, sizeof(first_name), "%s", page.row_count ? page.rows[0].name : "");
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_LOC, "", 0, 1, 1, &page) == EDITOR_HOST_OK
              && page.row_count == 1 && strcmp(page.rows[0].name, first_name) != 0,
        "page 1 holds the other");
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_LOC, "", 0, 2, 1, &page) == EDITOR_HOST_OK
              && page.row_count == 0 && page.total == 2,
        "page 2 is past the end");
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, 9999, "", 0, 0, 0, &page) == EDITOR_HOST_REFUSED,
        "an unknown kind is refused");
    Editor_HostCatalogPageFree(&page);

    /* exact, filters, the summary */
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_LOC, "test_door",
              TORIRSMAPED_CATALOG_EXACT, 0, 0, &page) == EDITOR_HOST_OK && page.row_count == 1,
        "exact search finds test_door");
    if( page.row_count == 1 )
    {
        const struct EditorHost_CatalogField* field = row_field(&page.rows[0], "category");
        check(page.rows[0].id == 0, "test_door has its table id");
        check(strcmp(page.rows[0].display, "Test door") == 0, "display is the name= field");
        check(field && strcmp(field->value, "door_cat") == 0, "the record's category is summarised");
        check(row_field(&page.rows[0], "op2") == NULL, "default fields are not summarised");
        check((page.rows[0].provenance & (TORIRSMAPED_PROV_CACHE | TORIRSMAPED_PROV_NAMES))
                  == (TORIRSMAPED_PROV_CACHE | TORIRSMAPED_PROV_NAMES),
            "provenance names the record's file and the id table");
    }
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_ANY, "multivar=varb9000", 0, 0, 0, &page)
                  == EDITOR_HOST_OK
              && page.row_count == 1 && strcmp(page.rows[0].name, "test_switch") == 0,
        "multivar=varb9000 names test_switch's varbit");
    if( page.row_count == 1 )
    {
        const struct EditorHost_CatalogField* slots = row_field(&page.rows[0], "slots");
        check(slots && strcmp(slots->value, "2") == 0, "a multiloc shell counts its slots");
    }
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_LOC, "op=Open test", 0, 0, 0, &page)
                  == EDITOR_HOST_OK
              && page.row_count == 1 && strcmp(page.rows[0].name, "test_door") == 0,
        "op=Open plus a free term");
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_NPC, "dialogue=yes", 0, 0, 0, &page)
                  == EDITOR_HOST_OK
              && page.row_count == 1 && strcmp(page.rows[0].name, "test_guide") == 0,
        "an [opnpc1] script gives the npc dialogue=yes");
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_VARBIT, "9000", TORIRSMAPED_CATALOG_EXACT,
              0, 0, &page) == EDITOR_HOST_OK
              && page.row_count == 1,
        "exact search by id");
    if( page.row_count == 1 )
    {
        const struct EditorHost_CatalogField* users = row_field(&page.rows[0], "users");
        check(users && strcmp(users->value, "1") == 0, "the varbit counts its one multi shell");
    }
    Editor_HostCatalogPageFree(&page);
    check(Editor_HostMapEdCatalogQuery(&host, TORIRSMAPED_CATALOG_TRIGGER, "oploc1,test_door",
              TORIRSMAPED_CATALOG_EXACT, 0, 0, &page) == EDITOR_HOST_OK
              && page.row_count == 1,
        "a trigger header is a record");
    if( page.row_count == 1 )
    {
        const struct EditorHost_CatalogField* line = row_field(&page.rows[0], "line");
        check(line && strcmp(line->value, "4") == 0, "the trigger knows its line");
    }
    Editor_HostCatalogPageFree(&page);

    /* the record view */
    check(Editor_HostMapEdCatalogRecord(&host, TORIRSMAPED_CATALOG_LOC, -1, "test_door", &record)
              == EDITOR_HOST_OK,
        "CATALOG_RECORD answers by name");
    {
        const struct EditorHost_CatalogRecordField* category = record_field(&record, "category");
        const struct EditorHost_CatalogRecordField* op1 = record_field(&record, "op1");
        const struct EditorHost_CatalogRecordField* op2 = record_field(&record, "op2");
        check(record.source_count == 2, "two sources: the id table, the record's file");
        check(category && strcmp(category->value, "door_cat") == 0, "the record's value");
        check(category && category->source >= 0
                  && strcmp(record.sources[category->source].path, "scripts/test_area/t/test.loc") == 0
                  && record.sources[category->source].provenance == TORIRSMAPED_PROV_CACHE,
            "category is provenanced to the record's listed file");
        check(op1 && op1->source >= 0
                  && strcmp(record.sources[op1->source].path, "scripts/test_area/t/test.loc") == 0,
            "op1 comes from the same block: one file states the record");
        check(op2 && strcmp(op2->value, "default") == 0, "the record view keeps default fields");
        check(category && record.sources[category->source].line == 2, "the record block's line");
    }
    Editor_HostCatalogRecordFree(&record);
    check(Editor_HostMapEdCatalogRecord(&host, TORIRSMAPED_CATALOG_LOC, 1, "", &record) == EDITOR_HOST_OK
              && strcmp(record.name, "test_switch") == 0,
        "CATALOG_RECORD answers by id");
    Editor_HostCatalogRecordFree(&record);
    check(Editor_HostMapEdCatalogRecord(&host, TORIRSMAPED_CATALOG_LOC, -1, "no_such_loc", &record)
              == EDITOR_HOST_ABSENT,
        "an unknown record is ABSENT");
    Editor_HostCatalogRecordFree(&record);

    /* the atlas */
    check(Editor_HostMapEdCatalogSquares(&host, &atlas) == EDITOR_HOST_OK, "CATALOG_SQUARES answers");
    check(atlas.storage_count == 2 && strcmp(atlas.storages[0], "maps") == 0
              && strcmp(atlas.storages[1], "maps/testworld") == 0,
        "storages: maps/, and the world folder that has no squares yet");
    check(atlas.area_count == 52, "the 52 world-map areas");
    check(atlas.square_count == 1, "one square on disk");
    sq = atlas_square(&atlas, 50, 50, "maps");
    check(sq != NULL, "m50_50's row");
    if( sq )
    {
        check(sq->primary_area >= 0 && strcmp(atlas.areas[sq->primary_area].internal_name, "main") == 0
                  && atlas.areas[sq->primary_area].is_main,
            "m50_50 is on the surface");
        check(sq->rgb != 0, "with a colour");
        check(sq->flags
                  == (TORIRSMAPED_SQUARE_HAS_JM2 | TORIRSMAPED_SQUARE_HAS_JL2 | TORIRSMAPED_SQUARE_HAS_LOCS),
            "jm2, jl2, locs; not open");
        check(sq->spawn_count > 0, "and its spawns");
    }
    Editor_HostCatalogSquaresFree(&atlas);

    /* DOC_CREATE: the new row reaches every window before anything is on disk */
    check(Editor_HostMapEdCatalogSquaresChanged(&host, &atlas) == 0, "no atlas broadcast yet");
    memset(&create, 0, sizeof(create));
    create.kind = EDITOR_DOC_SQUARE;
    snprintf(create.key, sizeof(create.key), "m51_50");
    snprintf(create.storage, sizeof(create.storage), "maps/testworld");
    create.template_kind = EDITOR_DOC_TEMPLATE_EMPTY;
    check(Editor_HostMapEdDocCreate(&host, &create) == EDITOR_HOST_OK, "DOC_CREATE in the world's folder");
    Editor_HostMapEdDrainFacts(&host, &sink);
    check(Editor_HostMapEdCatalogSquaresChanged(&host, &atlas) == 1, "DOC_CREATE broadcasts the atlas");
    sq = atlas_square(&atlas, 51, 50, "maps/testworld");
    check(sq && (sq->flags & TORIRSMAPED_SQUARE_CREATED) && (sq->flags & TORIRSMAPED_SQUARE_OPEN)
              && !(sq->flags & TORIRSMAPED_SQUARE_HAS_JM2),
        "the created square's row: open, created, nothing on disk");
    check(sq && sq->primary_area >= 0 && strcmp(atlas.areas[sq->primary_area].internal_name, "main") == 0,
        "and already claimed by its area");
    Editor_HostCatalogSquaresFree(&atlas);

    check(Editor_HostMapEdSave(&host, EDITOR_DOC_SQUARE, "m51_50") == 1, "Save writes the new square");
    Editor_HostMapEdDrainFacts(&host, &sink);
    check(Editor_HostMapEdCatalogSquaresChanged(&host, &atlas) == 1, "the save broadcasts the atlas");
    sq = atlas_square(&atlas, 51, 50, "maps/testworld");
    check(sq && !(sq->flags & TORIRSMAPED_SQUARE_CREATED) && (sq->flags & TORIRSMAPED_SQUARE_HAS_JM2)
              && (sq->flags & TORIRSMAPED_SQUARE_OPEN),
        "now on disk, still open, no longer 'created'");
    check(atlas.square_count == 2, "two squares on disk");
    Editor_HostCatalogSquaresFree(&atlas);

    Editor_HostClose(&host);
}

static void
part_c(const char* root)
{
    struct ToriRSMapEdCatalog* catalog = ToriRSMapEdCatalog_Create(root);
    struct ToriRSMapEdCatalogStats stats;
    struct ToriRSMapEdCatalogSquare square;
    char path[1024];
    char from[1024];
    char value[64];
    int record;

    ToriRSMapEdCatalog_Refresh(catalog, 1, &stats);
    check(stats.records > 0, "the scratch tree indexes");

    snprintf(path, sizeof(path), "%s/scripts/test_area/t/test.loc", root);
    write_text(path, "[test_door]\nname=Test door\ncategory=edited_category\n");
    ToriRSMapEdCatalog_Refresh(catalog, 1, &stats);
    check(stats.parsed == 1, "an edited record file is the only file re-parsed");
    record = first_record(catalog, TORIRSMAPED_CATALOG_LOC, "test_door", TORIRSMAPED_CATALOG_EXACT);
    check(record >= 0 && ToriRSMapEdCatalog_Field(catalog, record, "category", value, sizeof(value))
              && strcmp(value, "edited_category") == 0,
        "the edit is in the index");

    snprintf(from, sizeof(from), "%s/maps/m50_50.jm2", root);
    snprintf(path, sizeof(path), "%s/maps/m52_50.jm2", root);
    copy_file(from, path);
    ToriRSMapEdCatalog_Refresh(catalog, 1, &stats);
    check(stats.parsed == 1, "a new square is parsed alone");
    check(ToriRSMapEdCatalog_Square(catalog, "m52_50", &square) && square.rgb != 0,
        "and appears in the atlas, coloured");
    remove(path);
    ToriRSMapEdCatalog_RefreshMaps(catalog);
    check(!ToriRSMapEdCatalog_Square(catalog, "m52_50", &square), "a deleted square leaves the atlas");

    /* A new, empty world that sorts before the one holding a square: no file
     * changed, but every row's storage index moved. */
    snprintf(path, sizeof(path), "%s/maps/aworld", root);
    make_dirs(path);
    ToriRSMapEdCatalog_RefreshMaps(catalog);
    check(ToriRSMapEdCatalog_Square(catalog, "maps/testworld/m51_50", &square)
              && strcmp(square.storage, "maps/testworld") == 0,
        "a new world folder does not shift another world's squares");

    ToriRSMapEdCatalog_Free(catalog);
}

static long
stats_of(const struct ToriRSMapEdCatalog* catalog)
{
    struct ToriRSMapEdCatalogCounters c;
    ToriRSMapEdCatalog_Counters(catalog, &c);
    return c.stats;
}

static long
merges_of(const struct ToriRSMapEdCatalog* catalog)
{
    struct ToriRSMapEdCatalogCounters c;
    ToriRSMapEdCatalog_Counters(catalog, &c);
    return c.merges;
}

/** RefreshPaths over `rel` alone; checks it stat'ed that one file and nothing
 *  else. Returns what RefreshPaths returned. */
static int
refresh_one(
    struct ToriRSMapEdCatalog* catalog,
    const char* rel,
    const char* what)
{
    const char* rels[1];
    long const before = stats_of(catalog);
    int changed;
    char line[256];

    rels[0] = rel;
    changed = ToriRSMapEdCatalog_RefreshPaths(catalog, rels, 1);
    snprintf(line, sizeof(line), "%s: one stat, maps/ not re-stat'ed (%ld)", what, stats_of(catalog) - before);
    check(stats_of(catalog) - before == 1, line);
    return changed;
}

/* Part D: ToriRSMapEdCatalog_RefreshPaths, what a save calls with the files it
 * wrote. */
static void
part_d(
    const char* content,
    const char* root)
{
    struct ToriRSMapEdCatalog* catalog;
    struct ToriRSMapEdCatalogStats stats;
    struct ToriRSMapEdCatalogSquare square;
    struct stat st;
    struct utimbuf times;
    char path[1024];
    char from[1024];
    uint32_t maps;
    long before;
    int spawns;

    /* No index yet: nothing to refresh, nothing read. */
    catalog = ToriRSMapEdCatalog_Create(root);
    {
        const char* rels[1] = { "maps/m50_50.jl2" };
        check(ToriRSMapEdCatalog_RefreshPaths(catalog, rels, 1) == 0 && stats_of(catalog) == 0
                  && !ToriRSMapEdCatalog_Built(catalog),
            "RefreshPaths before the build reads nothing and builds nothing");
        check(ToriRSMapEdCatalog_RefreshPaths(catalog, NULL, 0) == 0, "no paths: nothing to do");
    }
    ToriRSMapEdCatalog_SetRefreshInterval(catalog, 3600);
    ToriRSMapEdCatalog_Refresh(catalog, 1, &stats);
    check(stats.records > 0, "part D: the scratch tree indexes");

    /* A saved .jl2: its new loc count, and the maps revision moves. */
    snprintf(path, sizeof(path), "%s/maps/m50_50.jl2", root);
    check(write_text(path, "==== LOC ====\n0 a\n0 b\nxxxx\n"), "m50_50.jl2 rewritten");
    maps = ToriRSMapEdCatalog_MapsRevision(catalog);
    check(refresh_one(catalog, "maps/m50_50.jl2", "a saved .jl2") == 1, "a saved .jl2 changes the index");
    check(ToriRSMapEdCatalog_Square(catalog, "m50_50", &square) && square.loc_count == 2,
        "the saved square shows its new loc count (2)");
    check(ToriRSMapEdCatalog_MapsRevision(catalog) != maps, "a square file moves the maps revision");

    /* The same size and the same mtime (a rewrite inside one second on
     * Windows): read again all the same. */
    check(stat(path, &st) == 0, "m50_50.jl2 stats");
    check(write_text(path, "==== LOC ====\n0 a\n0 b\n0 cc\n"), "m50_50.jl2 rewritten at the same size");
    times.actime = st.st_atime;
    times.modtime = st.st_mtime;
    check(utime(path, &times) == 0, "and given its old mtime back");
    (void)refresh_one(catalog, "maps/m50_50.jl2", "a same-size rewrite");
    check(ToriRSMapEdCatalog_Square(catalog, "m50_50", &square) && square.loc_count == 3,
        "a same-size, same-mtime rewrite is still re-read (3 locs)");

    /* A new square appears; then, deleted, its source goes. */
    snprintf(from, sizeof(from), "%s/maps/m50_50.jm2", root);
    snprintf(path, sizeof(path), "%s/maps/m53_50.jm2", root);
    check(copy_file(from, path), "m53_50.jm2 written");
    maps = ToriRSMapEdCatalog_MapsRevision(catalog);
    (void)refresh_one(catalog, "maps/m53_50.jm2", "a new square");
    check(ToriRSMapEdCatalog_Square(catalog, "m53_50", &square) && square.rgb != 0
              && (square.flags & TORIRSMAPED_SQUARE_HAS_JM2),
        "a new square appears in the atlas, coloured");
    check(ToriRSMapEdCatalog_MapsRevision(catalog) != maps, "and moves the maps revision");
    remove(path);
    maps = ToriRSMapEdCatalog_MapsRevision(catalog);
    check(refresh_one(catalog, "maps/m53_50.jm2", "a deleted square") == 1, "a deleted square changes the index");
    check(!ToriRSMapEdCatalog_Square(catalog, "m53_50", &square), "a deleted square's source goes");
    check(ToriRSMapEdCatalog_MapsRevision(catalog) != maps, "and moves the maps revision");
    check(first_record(catalog, TORIRSMAPED_CATALOG_SQUARE, "m53_50", TORIRSMAPED_CATALOG_EXACT) < 0,
        "no record names it");

    /* A spawn file: the atlas's spawn count follows; not a maps change (what
     * RefreshMaps and the sweep after it would have said). */
    check(ToriRSMapEdCatalog_Square(catalog, "m50_50", &square) && square.spawn_count > 0, "m50_50 has spawns");
    spawns = square.spawn_count;
    snprintf(path, sizeof(path), "%s/scripts/areas/world/t/m50_50.spawn", root);
    remove(path);
    maps = ToriRSMapEdCatalog_MapsRevision(catalog);
    (void)refresh_one(catalog, "scripts/areas/world/t/m50_50.spawn", "a removed spawn file");
    check(ToriRSMapEdCatalog_Square(catalog, "m50_50", &square) && square.spawn_count == 0,
        "a removed spawn file takes its spawns off the square");
    check(ToriRSMapEdCatalog_MapsRevision(catalog) == maps, "a spawn file is not a maps change");
    snprintf(from, sizeof(from), "%s/%s", content, g_tree_spawn);
    check(copy_file(from, path), "the spawn file put back");
    (void)refresh_one(catalog, "scripts/areas/world/t/m50_50.spawn", "a new spawn file");
    check(ToriRSMapEdCatalog_Square(catalog, "m50_50", &square) && square.spawn_count == spawns,
        "and back again");

    /* A record file. */
    snprintf(path, sizeof(path), "%s/scripts/test_area/t/test.loc", root);
    check(write_text(path, "[test_door]\nname=Test door\ncategory=saved_category\n"), "the record file rewritten");
    (void)refresh_one(catalog, "scripts/test_area/t/test.loc", "a saved record file");
    {
        char value[64];
        int record = first_record(catalog, TORIRSMAPED_CATALOG_LOC, "test_door", TORIRSMAPED_CATALOG_EXACT);
        check(record >= 0 && ToriRSMapEdCatalog_Field(catalog, record, "category", value, sizeof(value))
                  && strcmp(value, "saved_category") == 0,
            "a saved record's field is in the index");
    }

    /* Paths no scan records (a script no list names among them): nothing
     * stat'ed, nothing merged. */
    {
        const char* rels[] = { "maps/m50_50.filepack", "editor/areas.txt", "pack/t/sub/x.pack",
            "scripts/test_area/t/unlisted.rs2", "maps/m50_50/m50_50.jm2", "maps/x/y/m50_50.jm2",
            "maps/.w/m50_50.jm2" };
        long const merges = merges_of(catalog);
        before = stats_of(catalog);
        check(ToriRSMapEdCatalog_RefreshPaths(catalog, rels, (int)(sizeof(rels) / sizeof(rels[0]))) == 0,
            "paths no scan records change nothing");
        check(stats_of(catalog) == before && merges_of(catalog) == merges, "and are neither stat'ed nor merged");
    }

    /* The refresh interval and the pending-sweep flag were left alone. */
    before = stats_of(catalog);
    check(ToriRSMapEdCatalog_Refresh(catalog, 0, &stats) == 0 && stats.parsed == 0 && stats_of(catalog) == before,
        "RefreshPaths left no whole-tree refresh owed");

    /* A square in a world folder the storage list does not have yet. */
    snprintf(path, sizeof(path), "%s/maps/bworld", root);
    make_dirs(path);
    snprintf(from, sizeof(from), "%s/maps/m50_50.jm2", root);
    snprintf(path, sizeof(path), "%s/maps/bworld/m54_50.jm2", root);
    check(copy_file(from, path), "maps/bworld/m54_50.jm2 written");
    {
        const char* rels[1] = { "maps/bworld/m54_50.jm2" };
        check(ToriRSMapEdCatalog_RefreshPaths(catalog, rels, 1) == 1, "a square in a new world changes the index");
    }
    check(ToriRSMapEdCatalog_Square(catalog, "maps/bworld/m54_50", &square)
              && strcmp(square.storage, "maps/bworld") == 0,
        "the new world's square has its own storage");
    check(ToriRSMapEdCatalog_Square(catalog, "maps/testworld/m51_50", &square)
              && strcmp(square.storage, "maps/testworld") == 0,
        "and another world's square keeps its own");

    /* A sweep in flight runs on, and keeps what the save added. */
    ToriRSMapEdCatalog_SetRefreshInterval(catalog, 0);
    (void)ToriRSMapEdCatalog_Query(catalog, TORIRSMAPED_CATALOG_LOC, "", 0, NULL, 0);
    (void)ToriRSMapEdCatalog_Service(catalog, 1e-6);
    check(ToriRSMapEdCatalog_Working(catalog), "a sweep is part way");
    snprintf(from, sizeof(from), "%s/maps/m50_50.jm2", root);
    snprintf(path, sizeof(path), "%s/maps/m55_50.jm2", root);
    check(copy_file(from, path), "m55_50.jm2 written");
    (void)refresh_one(catalog, "maps/m55_50.jm2", "a new square mid-sweep");
    check(ToriRSMapEdCatalog_Square(catalog, "m55_50", &square), "the square is in the atlas at once");
    check(ToriRSMapEdCatalog_Square(catalog, "m50_50", &square) && square.loc_count == 3
              && ToriRSMapEdCatalog_Square(catalog, "maps/bworld/m54_50", &square),
        "and nothing the sweep has not reached yet left the index");
    check(ToriRSMapEdCatalog_Working(catalog), "and the sweep was not ended");
    for( int i = 0; i < 100000 && ToriRSMapEdCatalog_Working(catalog); i++ )
        (void)ToriRSMapEdCatalog_Service(catalog, 1000.0);
    check(!ToriRSMapEdCatalog_Working(catalog), "the sweep ends");
    check(ToriRSMapEdCatalog_Square(catalog, "m55_50", &square)
              && ToriRSMapEdCatalog_Square(catalog, "maps/bworld/m54_50", &square)
              && ToriRSMapEdCatalog_Square(catalog, "m50_50", &square) && square.loc_count == 3,
        "and what the saves added is still there");
    remove(path);

    ToriRSMapEdCatalog_Free(catalog);
}

int
main(
    int argc,
    char** argv)
{
    char root[1024];

    if( argc != 3 )
    {
        fprintf(stderr, "usage: catalog_test <content-dir> <scratch-dir>\n");
        return 2;
    }

    part_a(argv[1]);

    snprintf(root, sizeof(root), "%s/content", argv[2]);
    check(build_scratch(argv[1], root), "the scratch tree is written");
    part_b(root);
    part_c(root);
    part_d(argv[1], root);

    printf("catalog_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
