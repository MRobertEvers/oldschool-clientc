/*
 * sscompile — RuneScript source to script.dat / script.idx.
 *
 *   sscompile --src DIR --out DIR [--pack DIR]... [--component-root DIR]...
 *             [--constants DIR] [--content-root DIR] [--seams DIR]...
 *             [--lane NAME]... [--no-lane NAME]... [--list-lanes]
 *
 * --src        directory of .rs2 sources, searched recursively
 * --out        where script.dat and script.idx are written
 * --pack       directory of id=name .pack files (defaults to <src>/../pack).
 *              Repeatable, and later directories are loaded after earlier ones —
 *              a content tree splits its names between the ones the cache holds
 *              and the ones only the server has.
 * --component-root
 *              additional content roots holding interface member indexes. This is
 *              how a feature overlay contributes component symbols without
 *              leaking its records into the ordinary client walk.
 * --constants  root to search for .constant files (defaults to <src>)
 * --content-root
 *              the tree holding `ported/` (defaults to <src>/../..)
 * --seams      a source root whose declarations are defaults a lane may replace
 *              (defaults to <src>/lane_seams when that directory exists)
 * --lane       compile this lane, named by its directory under `ported/`
 * --no-lane    leave this lane out even though its descriptor says default=on
 * --list-lanes print the lanes this tree declares, and stop
 * --full       recompile every unit (the incremental build keeps the ids)
 * --renumber   forget the stable ids and number the tree afresh
 * --verbose    print every unit's line, not only those that compiled
 * --dry-run    print what is stale and why; write nothing
 * --explain F  print why the unit (or input) matching F is stale; write nothing
 * --serve DIR  the content selftest's recompile loop; a non-incremental build
 *
 * A build is incremental: <out>/ssc.state remembers what every source file
 * compiled to and what it asked the symbol table, and only the files whose text
 * or answers moved compile again. See ssc_build.h and docs/serverpack.md.
 *
 * Lanes are described by `<content-root>/ported/<lane>/lane.ini` and nothing
 * else — see ssc_lane.h. A lane the build does not select contributes no
 * scripts, no symbols and no component names, and its feature constant reads 0;
 * its server scripts are subtracted from the `--src` walk they live inside.
 *
 * Sources are compiled in sorted path order so script ids are stable across
 * machines. That matters more than it looks: a gosub is compiled to a script
 * *id*, so an unstable ordering silently repoints every call in the pack.
 */

#include "mem/torirs_mem.h"
#include "content/content_register.h"
#include "ssc.h"
#include "ssc_build.h"
#include "ssc_hash.h"
#include "ssc_lane.h"
#include "ssvm_provider.h"
#include "rscache_nameids.h"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

static void
collect_constants(
    const char* dir,
    char*** files,
    int* count);

enum
{
    /* Explicit --pack roots plus every enabled lane's. Was 8, which the four
     * lanes and two defaults already filled. */
    SSC_MAIN_MAX_PACKS = 64,
    SSC_MAIN_MAX_COMPONENT_ROOTS = 64,
    SSC_MAIN_MAX_SOURCE_ROOTS = 64,
    /* `<official> -> <copy>` lines of one `--sources` list. */
    SSC_MAIN_MAX_REPLACED = 256
};

static void
usage(void)
{
    fprintf(stderr,
            "usage: sscompile --src DIR --out DIR [--pack DIR]... "
            "[--component-root DIR]... [--constants DIR] [--content-root DIR] "
            "[--seams DIR]... [--lane NAME]... [--no-lane NAME]... [--list-lanes] [--serve DIR]\n"
            "                 [--sources FILE]  (compile exactly the .rs2 files FILE lists, one per\n"
            "                                    line, relative to the content root; `dir/` lines\n"
            "                                    are roots; `<official> -> <copy>` leaves the\n"
            "                                    official script out for the copy under a root)\n"
            "                 [--full] [--renumber] [--verbose] [--dry-run] [--explain FILE]\n");
}

static int
path_exists(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0;
}

/* Everything the symbol table is loaded from, so the load can be a callback:
 * an incremental build that finds nothing changed never loads it at all. */
struct SymbolSources
{
    const char* const* packs;
    int pack_count;
    const char* const* component_roots;
    int component_root_count;
    const char* constants;
    const char* content_root;
    const char* src;
    const struct SSC_LaneSet* lane_set;
    /* `--sources`: the `.constant` files the list names (no constant walk). */
    const char* const* constant_files;
    int constant_file_count;
    /* `--sources`: the directory lines after the first (`src`), each a root
     * whose `.varp` declarations count as `src`'s do (a world's own folder,
     * server/scripts/torirs/). */
    const char* const* extra_roots;
    int extra_root_count;
};

static int
load_symbols(void* context, struct SSC_Symbols* symbols)
{
    const struct SymbolSources* sources = (const struct SymbolSources*)context;
    int symbol_count = 0;
    int component_count = 0;
    int constant_count = 0;
    int dbcolumn_count = 0;
    int i;
    int j;

    for( i = 0; i < sources->pack_count; i++ )
    {
        int loaded = SSC_SymbolsLoadPackDir(symbols, sources->packs[i]);

        /*
         * A missing --pack directory warns rather than fails.
         *
         * It used to be fatal, which looked careful and was not: a content tree
         * splits its names across several directories and the *set* of them
         * changes as the tree is reorganised, so one that has not been created
         * yet stopped the build for every tree, including the ones that never
         * had it. Nothing can pass silently either way — a name that does not
         * resolve is still a hard compile error a few lines below, so the only
         * thing tolerating this loses is a worse diagnostic for a typo'd path.
         */
        if( loaded < 0 )
        {
            fprintf(stderr, "sscompile: no symbol packs at %s (skipping)\n", sources->packs[i]);
            continue;
        }
        symbol_count += loaded;
    }
    /* A lane's single-file indexes, after its directories: same table, and the
     * file is named because the directory around it must not be read. */
    for( i = 0; i < sources->lane_set->count; i++ )
    {
        const struct SSC_Lane* lane = &sources->lane_set->lanes[i];

        if( !lane->enabled )
            continue;
        for( j = 0; j < lane->pack_file_count; j++ )
        {
            int loaded = SSC_SymbolsLoadPackFile(symbols, lane->pack_files[j]);

            if( loaded < 0 )
            {
                fprintf(stderr, "sscompile: lane '%s' names a missing index %s\n", lane->name,
                        lane->pack_files[j]);
                return 0;
            }
            symbol_count += loaded;
        }
    }
    /*
     * Components, after the packs because they compose against the interface ids
     * those load. There is no `pack/component.pack`: a component's name lives in
     * `interfaces/<name>.compack` and its id is `(interface << 16) | child`.
     */
    component_count = SSC_SymbolsLoadComponentDir(symbols, sources->content_root);
    for( i = 0; i < sources->component_root_count; i++ )
    {
        int loaded = SSC_SymbolsLoadComponentDir(symbols, sources->component_roots[i]);

        if( loaded < 0 )
        {
            fprintf(stderr, "sscompile: no component indexes at %s (skipping)\n",
                    sources->component_roots[i]);
            continue;
        }
        component_count += loaded;
    }
    /* Imported cache schemas live beside their all.<type>.compack indexes.
     * Load them only after every pack directory has contributed table names;
     * a column token needs the table id in order to be composed. */
    for( i = 0; i < sources->pack_count; i++ )
    {
        int loaded = SSC_SymbolsLoadDbTableDir(symbols, sources->packs[i]);

        if( loaded > 0 )
            dbcolumn_count += loaded;
    }
    if( sources->constants )
    {
        int loaded;

        constant_count = SSC_SymbolsLoadConstantDir(symbols, sources->constants);
        loaded = SSC_SymbolsLoadDbTableDir(symbols, sources->constants);
        if( loaded > 0 )
            dbcolumn_count += loaded;
    }
    /* A `--sources` list's other roots (a world's own folder): their
     * `.dbtable` files, as `src`'s are read above. A world's tables were
     * otherwise never this compile's (the extras world's curse_table). */
    for( i = 0; i < sources->extra_root_count; i++ )
    {
        int loaded = SSC_SymbolsLoadDbTableDir(symbols, sources->extra_roots[i]);

        if( loaded > 0 )
            dbcolumn_count += loaded;
    }
    for( i = 0; i < sources->constant_file_count; i++ )
    {
        int loaded = SSC_SymbolsLoadConstants(symbols, sources->constant_files[i]);

        if( loaded < 0 )
        {
            fprintf(stderr, "sscompile: --sources names %s, which does not load\n",
                    sources->constant_files[i]);
            return 0;
        }
        constant_count += loaded;
    }
    /*
     * Every lane's flag, both ways round.
     *
     * A lane that is off still has to *have* its constant, at 0: shared files
     * test `^curses_enabled` unconditionally, and an undefined constant is a
     * compile error rather than a false. This is the build's answer, not
     * content's — no file in the tree can know which lanes this pack was asked
     * for — which is why it is declared here rather than staged into a copy of
     * the constant tree, as it was when a python step owned the same two values.
     */
    for( i = 0; i < sources->lane_set->count; i++ )
    {
        const struct SSC_Lane* lane = &sources->lane_set->lanes[i];
        char origin[256];

        if( !lane->constant[0] )
            continue;
        snprintf(origin, sizeof(origin), "lane %s", lane->name);
        if( !SSC_SymbolsDefineConstant(symbols, lane->constant, lane->enabled ? "1" : "0",
                                       origin) )
        {
            fprintf(stderr, "sscompile: lane '%s' cannot declare ^%s\n", lane->name,
                    lane->constant);
            return 0;
        }
        constant_count += (constant_count >= 0);
    }
    SSC_SymbolsSeedBuiltins(symbols);

    /*
     * Which varps other variables live inside, and which of those content has
     * declared it may still write whole. Both after the packs, because the first
     * resolves `basevar=<name>` through the varp symbols and the second resolves
     * the `[section]` headers of a `.varp` the same way.
     */
    for( i = 0; i < sources->pack_count; i++ )
        SSC_SymbolsLoadVarbitBases(symbols, sources->packs[i]);
    if( sources->src )
        SSC_SymbolsLoadVarpDecls(symbols, sources->src);
    /* Every other root of a `--sources` list too. Read from `src` alone, a
     * world's own `.varp` files were never this compile's inputs: its
     * declarations went unread, and the server's boot, which walks every root
     * the pack manifest names, called each of them new on every start (two
     * stale files on a freshly built torirs pair, 2026-12-12). */
    for( i = 0; i < sources->extra_root_count; i++ )
        SSC_SymbolsLoadVarpDecls(symbols, sources->extra_roots[i]);

    /* The two exemptions are counted apart because they are not the same claim:
     * `wholewrite` licenses destroying a neighbour's variable, `wholeread` only
     * licenses reading the packed word. One number would have hidden a rise in
     * the first behind a rise in the second. */
    printf("symbols: %d from packs, %d components, %d constants, %d db columns, "
           "%d carrier varp(s), %d whole-write exemption(s), %d whole-read\n",
           symbol_count, component_count, constant_count < 0 ? 0 : constant_count,
           dbcolumn_count < 0 ? 0 : dbcolumn_count, symbols->carrier_count,
           symbols->exempt_count, symbols->read_exempt_count);

    /*
     * Before a single line is compiled, and fatal.
     *
     * A table that answers a name two ways does not fail loudly later — it
     * compiles, to whichever answer the sort happened to put first. See
     * SSC_SymbolsValidate for the two rules and why both cost nothing today.
     */
    {
        int problems = SSC_SymbolsValidate(symbols);

        if( problems )
        {
            fprintf(stderr, "sscompile: %d symbol-table problem(s) — refusing to compile\n",
                    problems);
            return 0;
        }
    }
    return 1;
}

static int
ssc_main_body(int argc, char** argv)
{
    const char* src = NULL;
    const char* out = NULL;
    const char* packs[SSC_MAIN_MAX_PACKS];
    int pack_count = 0;
    const char* component_roots[SSC_MAIN_MAX_COMPONENT_ROOTS];
    int component_root_count = 0;
    const char* constants = NULL;
    const char* content_root = NULL;
    const char* seams[SSC_MAIN_MAX_SOURCE_ROOTS];
    int seam_count = 0;
    const char* wanted_lanes[SSC_LANE_MAX];
    int wanted_lane_count = 0;
    const char* unwanted_lanes[SSC_LANE_MAX];
    int unwanted_lane_count = 0;
    int list_lanes = 0;
    int full = 0;
    int renumber = 0;
    int verbose = 0;
    int dry_run = 0;
    const char* explain = NULL;
    char lanes_label[512];
    struct SymbolSources sources;
    struct SSC_LaneSet lane_set;
    struct SSC_SourceRoot source_roots[SSC_MAIN_MAX_SOURCE_ROOTS];
    int source_root_count = 0;
    /* Every lane's script directories, plus the seam roots, plus the scripts a
     * `--sources` list replaces. */
    const char* excludes[SSC_LANE_MAX * SSC_LANE_PATHS_MAX + SSC_MAIN_MAX_SOURCE_ROOTS +
                         SSC_MAIN_MAX_REPLACED];
    /* `<official> -> <copy>`: the official script, left out of every walk, and
     * the world's copy, which a directory line of the same list compiles. */
    char replaced[SSC_MAIN_MAX_REPLACED][2][1024];
    int replaced_count = 0;
    int exclude_count = 0;
    int enabled_lane_count = 0;
    char pack_default[1024];
    char configs_default[1024];
    char content_root_default[1024];
    char seam_default[1024];
    struct SSC_Symbols symbols;
    struct SSC_Compiler* compiler;
    const char* serve = NULL;
    /* `--sources <file>`: the scripts to compile, one path per line relative
     * to the content root; nothing else is compiled. */
    const char* sources_list = NULL;
    static char sources_src[1200];
    static char sources_roots[SSC_MAIN_MAX_SOURCE_ROOTS][1200];
    static const char* sources_root_ptrs[SSC_MAIN_MAX_SOURCE_ROOTS];
    int sources_root_count = 0;
    char** source_files = NULL;
    int source_file_count = 0;
    char** constant_files = NULL;
    int constant_file_count = 0;
    struct SSC_Diag diag;
    int i;
    int j;
    int status = 0;

    for( i = 1; i < argc; i++ )
    {
        if( strcmp(argv[i], "--serve") == 0 && i + 1 < argc )
            serve = argv[++i];
        else if( strcmp(argv[i], "--src") == 0 && i + 1 < argc )
            src = argv[++i];
        else if( strcmp(argv[i], "--sources") == 0 && i + 1 < argc )
            sources_list = argv[++i];
        else if( strcmp(argv[i], "--out") == 0 && i + 1 < argc )
            out = argv[++i];
        else if( strcmp(argv[i], "--pack") == 0 && i + 1 < argc )
        {
            if( pack_count == (int)(sizeof(packs) / sizeof(packs[0])) )
            {
                fprintf(stderr, "sscompile: too many --pack directories\n");
                return 2;
            }
            packs[pack_count++] = argv[++i];
        }
        else if( strcmp(argv[i], "--constants") == 0 && i + 1 < argc )
            constants = argv[++i];
        else if( strcmp(argv[i], "--component-root") == 0 && i + 1 < argc )
        {
            if( component_root_count ==
                (int)(sizeof(component_roots) / sizeof(component_roots[0])) )
            {
                fprintf(stderr, "sscompile: too many --component-root directories\n");
                return 2;
            }
            component_roots[component_root_count++] = argv[++i];
        }
        else if( strcmp(argv[i], "--content-root") == 0 && i + 1 < argc )
            content_root = argv[++i];
        else if( strcmp(argv[i], "--seams") == 0 && i + 1 < argc )
        {
            if( seam_count == (int)(sizeof(seams) / sizeof(seams[0])) )
            {
                fprintf(stderr, "sscompile: too many --seams directories\n");
                return 2;
            }
            seams[seam_count++] = argv[++i];
        }
        else if( strcmp(argv[i], "--lane") == 0 && i + 1 < argc )
        {
            if( wanted_lane_count == (int)(sizeof(wanted_lanes) / sizeof(wanted_lanes[0])) )
            {
                fprintf(stderr, "sscompile: too many --lane names\n");
                return 2;
            }
            wanted_lanes[wanted_lane_count++] = argv[++i];
        }
        else if( strcmp(argv[i], "--no-lane") == 0 && i + 1 < argc )
        {
            if( unwanted_lane_count ==
                (int)(sizeof(unwanted_lanes) / sizeof(unwanted_lanes[0])) )
            {
                fprintf(stderr, "sscompile: too many --no-lane names\n");
                return 2;
            }
            unwanted_lanes[unwanted_lane_count++] = argv[++i];
        }
        else if( strcmp(argv[i], "--list-lanes") == 0 )
            list_lanes = 1;
        else if( strcmp(argv[i], "--full") == 0 )
            full = 1;
        else if( strcmp(argv[i], "--renumber") == 0 )
            renumber = 1;
        else if( strcmp(argv[i], "--verbose") == 0 )
            verbose = 1;
        else if( strcmp(argv[i], "--dry-run") == 0 )
            dry_run = 1;
        else if( strcmp(argv[i], "--explain") == 0 && i + 1 < argc )
            explain = argv[++i];
        else
        {
            usage();
            return 2;
        }
    }

    if( (!src && !sources_list) || (!out && !list_lanes) )
    {
        usage();
        return 2;
    }
    /*
     * A directory line in `--sources` (`server/scripts/`, ending in `/`): every
     * script under it, as `--src` walks it (a `.revision` folder below is never
     * entered). The first one IS the `--src` root, with its lanes, seams and
     * constants, so a list of just `server/scripts/` compiles exactly what
     * `--src server/scripts` does; a later one (`server/scripts/torirs/`, a
     * world's own folder) is one more source root, entered although marked,
     * because the list names it.
     */
    if( sources_list && content_root && !src )
    {
        FILE* f = fopen(sources_list, "r");
        char line[1024];

        if( f )
        {
            while( fgets(line, sizeof(line), f) )
            {
                char* p = line;
                size_t n;

                while( *p == ' ' || *p == '\t' )
                    p++;
                n = strlen(p);
                while( n > 0 && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ') )
                    p[--n] = '\0';
                if( strstr(p, " -> ") && p[0] != ';' && p[0] != '#' && !(p[0] == '/' && p[1] == '/') )
                {
                    /* A replacement (docs/PACK_REVCONFIG.md, "A world's copy of an
                     * official script"): the world keeps its own copy of an official
                     * script and compiles that one instead. */
                    char* arrow = strstr(p, " -> ");
                    char* copy = arrow + 4;
                    char* end = arrow;

                    while( end > p && (end[-1] == ' ' || end[-1] == '\t') )
                        end--;
                    *end = '\0';
                    while( *copy == ' ' || *copy == '\t' )
                        copy++;
                    if( replaced_count == SSC_MAIN_MAX_REPLACED )
                    {
                        fprintf(stderr, "sscompile: --sources %s: too many replacement lines\n",
                                sources_list);
                        fclose(f);
                        return 2;
                    }
                    snprintf(replaced[replaced_count][0], sizeof(replaced[0][0]), "%s/%s",
                             content_root, p);
                    snprintf(replaced[replaced_count][1], sizeof(replaced[0][1]), "%s/%s",
                             content_root, copy);
                    if( !path_exists(replaced[replaced_count][0]) ||
                        !path_exists(replaced[replaced_count][1]) || strcmp(p, copy) == 0 )
                    {
                        fprintf(stderr,
                                "sscompile: --sources %s: `%s -> %s`: both scripts must exist and "
                                "differ\n",
                                sources_list, p, copy);
                        fclose(f);
                        return 2;
                    }
                    replaced_count++;
                    continue;
                }
                if( n < 2 || p[n - 1] != '/' )
                    continue;
                p[n - 1] = '\0';
                if( !src )
                {
                    snprintf(sources_src, sizeof(sources_src), "%s/%s", content_root, p);
                    src = sources_src;
                }
                else
                {
                    if( sources_root_count == SSC_MAIN_MAX_SOURCE_ROOTS )
                    {
                        fprintf(stderr, "sscompile: --sources %s: too many directory lines\n",
                                sources_list);
                        fclose(f);
                        return 2;
                    }
                    snprintf(sources_roots[sources_root_count], sizeof(sources_roots[0]), "%s/%s",
                             content_root, p);
                    collect_constants(sources_roots[sources_root_count], &constant_files,
                                      &constant_file_count);
                    sources_root_count++;
                }
            }
            fclose(f);
        }
    }
    for( i = 0; i < replaced_count; i++ )
    {
        /* The copy is compiled by a directory line's walk, and only by one
         * that is not the official script's own: a copy outside every root,
         * or under the root that walks the official file and nothing else of
         * this list, would leave the script out or compile it twice. */
        int under = 0;

        for( j = 0; j < sources_root_count && !under; j++ )
        {
            size_t length = strlen(sources_roots[j]);

            under = strncmp(replaced[i][1], sources_roots[j], length) == 0 &&
                    replaced[i][1][length] == '/';
        }
        if( !under )
        {
            fprintf(stderr,
                    "sscompile: --sources %s: %s replaces %s and is under no directory line "
                    "after the first\n",
                    sources_list, replaced[i][1], replaced[i][0]);
            return 2;
        }
        excludes[exclude_count++] = replaced[i][0];
    }
    /* `--sources` compiles exactly the listed set: no tree walk, no lanes, no
     * seams (docs/PACK_REVCONFIG.md, "Nothing inherits"). It needs the content
     * root the list is relative to. */
    if( sources_list && (!content_root || (src && src != sources_src)) )
    {
        fprintf(stderr, "sscompile: --sources takes --content-root and no --src\n");
        return 2;
    }

    if( !content_root )
    {
        /* `--src` points at server/scripts, so the tree root is two levels up —
         * the same relationship the pack defaults below rely on. */
        snprintf(content_root_default, sizeof(content_root_default), "%s/../..", src);
        content_root = content_root_default;
    }

    /*
     * Lanes, before anything is loaded: they contribute packs, component roots,
     * constants and sources, and subtract sources.
     */
    /* `--sources` discovers no lanes: the set stays empty. */
    memset(&lane_set, 0, sizeof(lane_set));
    if( (!sources_list || src) && SSC_LanesDiscover(&lane_set, content_root) < 0 )
        return 2;
    for( i = 0; i < lane_set.count; i++ )
        lane_set.lanes[i].enabled = lane_set.lanes[i].enabled_by_default;
    for( i = 0; i < wanted_lane_count; i++ )
    {
        struct SSC_Lane* lane = SSC_LaneFind(&lane_set, wanted_lanes[i]);

        /*
         * Fatal, and it has to be. A misspelled lane name that merely warned
         * would produce a pack missing a whole body of content, which reads as
         * "the feature is broken" rather than "the build did not include it" —
         * the exact confusion lanes exist to end.
         */
        if( !lane )
        {
            fprintf(stderr, "sscompile: no lane '%s' under %s/ported\n", wanted_lanes[i],
                    content_root);
            fprintf(stderr, "  declared lanes:%s", lane_set.count ? "" : " (none)");
            for( j = 0; j < lane_set.count; j++ )
                fprintf(stderr, " %s", lane_set.lanes[j].name);
            fprintf(stderr, "\n");
            return 2;
        }
        lane->enabled = 1;
    }
    for( i = 0; i < unwanted_lane_count; i++ )
    {
        struct SSC_Lane* lane = SSC_LaneFind(&lane_set, unwanted_lanes[i]);

        if( !lane )
        {
            fprintf(stderr, "sscompile: no lane '%s' under %s/ported\n", unwanted_lanes[i],
                    content_root);
            return 2;
        }
        lane->enabled = 0;
    }

    if( list_lanes )
    {
        for( i = 0; i < lane_set.count; i++ )
        {
            const struct SSC_Lane* lane = &lane_set.lanes[i];

            printf("%s\t%s\tdefault=%s\tconstant=%s\n", lane->name,
                   lane->enabled ? "on" : "off", lane->enabled_by_default ? "on" : "off",
                   lane->constant[0] ? lane->constant : "-");
        }
        return 0;
    }

    /*
     * The tree's own defaults before any lane's, so `pack_count == 0` still
     * means "the caller named no pack directory" rather than "no lane did".
     */
    if( pack_count == 0 )
    {
        /*
         * Both levels of index, because a tree keeps them in different places:
         * its revision's folder, `pack/<rev>/` (RSCache_TreePackDir; there is
         * no pack/ root), names the archives of each cache index and holds our
         * name tables, and `configs/` names the records inside them. `--src`
         * points at `server/scripts`, so the tree root is two levels up.
         */
        char root[1024];

        snprintf(root, sizeof(root), "%s/../..", src);
        if( !RSCache_TreePackDir(root, pack_default, sizeof(pack_default)) )
        {
            fprintf(stderr,
                    "sscompile: %s/meta.ini names no [cache] rev_name, so the tree's pack folder "
                    "(pack/<rev_name>/) is not known: pass --pack\n",
                    root);
            return 2;
        }
        packs[pack_count++] = pack_default;
        snprintf(configs_default, sizeof(configs_default), "%s/../../configs", src);
        packs[pack_count++] = configs_default;
    }

    for( i = 0; i < lane_set.count; i++ )
    {
        struct SSC_Lane* lane = &lane_set.lanes[i];

        if( lane->enabled )
            enabled_lane_count++;
        for( j = 0; j < lane->script_count; j++ )
        {
            /*
             * A lane's server scripts sit *inside* the `--src` tree, so the
             * exclusion is unconditional and the lane's own root is what puts
             * them back. Excluding only when the lane was off looked equivalent
             * and was not: an enabled lane was then walked twice, once by `--src`
             * and once as its own root, and every name in it was a duplicate
             * declaration. An exclusion never cancels its own root
             * (SSC_CompileRoots), which is what makes the pair work.
             *
             * A lane whose scripts directory does not exist excludes nothing and
             * adds an empty root; both are no-ops.
             */
            excludes[exclude_count++] = lane->scripts[j];
            if( !lane->enabled )
                continue;
            if( source_root_count == SSC_MAIN_MAX_SOURCE_ROOTS )
            {
                fprintf(stderr, "sscompile: too many lane source roots\n");
                return 2;
            }
            source_roots[source_root_count].dir = lane->scripts[j];
            source_roots[source_root_count].weak = 0;
            source_root_count++;
        }
        if( !lane->enabled )
            continue;
        for( j = 0; j < lane->pack_count; j++ )
        {
            if( pack_count == SSC_MAIN_MAX_PACKS )
            {
                fprintf(stderr, "sscompile: too many --pack directories\n");
                return 2;
            }
            packs[pack_count++] = lane->packs[j];
        }
        for( j = 0; j < lane->component_root_count; j++ )
        {
            if( component_root_count == SSC_MAIN_MAX_COMPONENT_ROOTS )
            {
                fprintf(stderr, "sscompile: too many --component-root directories\n");
                return 2;
            }
            component_roots[component_root_count++] = lane->component_roots[j];
        }
    }

    if( !constants )
        constants = src;

    /* The list: `.rs2` lines are the scripts, `.constant` lines the constants
     * they read. Any other line is the list being wrong. */
    if( sources_list )
    {
        FILE* f = fopen(sources_list, "r");
        char line[1024];

        if( !f )
        {
            fprintf(stderr, "sscompile: --sources %s does not open\n", sources_list);
            return 2;
        }
        while( fgets(line, sizeof(line), f) )
        {
            char* p = line;
            size_t n;
            char path[1200];

            while( *p == ' ' || *p == '\t' )
                p++;
            n = strlen(p);
            while( n > 0 && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ') )
                p[--n] = '\0';
            if( n == 0 || p[0] == ';' || p[0] == '#' || (p[0] == '/' && p[1] == '/') )
                continue;
            if( p[n - 1] == '/' || strstr(p, " -> ") )
                continue; /* a directory or replacement line: read above */
            snprintf(path, sizeof(path), "%s/%s", content_root, p);
            if( n > 4 && strcmp(p + n - 4, ".rs2") == 0 )
            {
                source_files = (char**)realloc(
                    source_files, (size_t)(source_file_count + 1) * sizeof(*source_files));
                assert(source_files);
                source_files[source_file_count] = strdup(path);
                assert(source_files[source_file_count]);
                source_file_count++;
            }
            else if( n > 9 && strcmp(p + n - 9, ".constant") == 0 )
            {
                constant_files = (char**)realloc(
                    constant_files, (size_t)(constant_file_count + 1) * sizeof(*constant_files));
                assert(constant_files);
                constant_files[constant_file_count] = strdup(path);
                assert(constant_files[constant_file_count]);
                constant_file_count++;
            }
            else
            {
                fprintf(stderr, "sscompile: --sources %s: '%s' is neither a .rs2 nor a .constant\n",
                        sources_list, p);
                fclose(f);
                return 2;
            }
        }
        fclose(f);
        if( source_file_count == 0 && !src )
        {
            fprintf(stderr, "sscompile: --sources %s lists no script\n", sources_list);
            return 2;
        }
    }

    /*
     * `--src` last among the strong roots and the seams last of all, so the
     * declaration order is: the base tree, then the lanes it does have, then the
     * defaults for the lanes it does not. Only that order lets a seam see that
     * its name is already taken (SSC_CompileRoots).
     */
    if( source_root_count == SSC_MAIN_MAX_SOURCE_ROOTS )
    {
        fprintf(stderr, "sscompile: too many source roots\n");
        return 1;
    }
    if( src )
    {
        source_roots[source_root_count].dir = src;
        source_roots[source_root_count].weak = 0;
        source_root_count++;
    }
    for( i = 0; i < sources_root_count; i++ )
    {
        if( source_root_count == SSC_MAIN_MAX_SOURCE_ROOTS )
        {
            fprintf(stderr, "sscompile: too many source roots\n");
            return 1;
        }
        source_roots[source_root_count].dir = sources_roots[i];
        source_roots[source_root_count].weak = 0;
        source_root_count++;
    }
    /* The convention, so a tree that has seams does not have to say so on every
     * command line and one that has none needs no flag at all. */
    if( seam_count == 0 && src )
    {
        snprintf(seam_default, sizeof(seam_default), "%s/lane_seams", src);
        if( path_exists(seam_default) )
            seams[seam_count++] = seam_default;
    }
    for( i = 0; i < seam_count; i++ )
    {
        if( source_root_count == SSC_MAIN_MAX_SOURCE_ROOTS )
        {
            fprintf(stderr, "sscompile: too many source roots\n");
            return 1;
        }
        source_roots[source_root_count].dir = seams[i];
        source_roots[source_root_count].weak = 1;
        source_root_count++;
    }

    sources.packs = packs;
    sources.pack_count = pack_count;
    sources.component_roots = component_roots;
    sources.component_root_count = component_root_count;
    sources.constants = constants;
    sources.content_root = content_root;
    sources.src = src;
    sources.lane_set = &lane_set;
    sources.constant_files = (const char* const*)constant_files;
    sources.constant_file_count = constant_file_count;
    for( i = 0; i < sources_root_count; i++ )
        sources_root_ptrs[i] = sources_roots[i];
    sources.extra_roots = sources_root_ptrs;
    sources.extra_root_count = sources_root_count;

    /* Named, not counted. "3 of 4 lanes" is exactly the report that lets a
     * session spend an hour on content that was never compiled. */
    lanes_label[0] = '\0';
    if( lane_set.count )
    {
        printf("lanes: %d of %d compiled —", enabled_lane_count, lane_set.count);
        for( i = 0; i < lane_set.count; i++ )
        {
            printf(" %s=%s", lane_set.lanes[i].name, lane_set.lanes[i].enabled ? "on" : "off");
            if( lane_set.lanes[i].enabled )
            {
                size_t used = strlen(lanes_label);

                snprintf(lanes_label + used, sizeof(lanes_label) - used, "%s%s", used ? " " : "",
                         lane_set.lanes[i].name);
            }
        }
        printf("\n");
    }

    /*
     * The incremental build, unless a --serve session wants the whole program in
     * memory to recompile against. Everything that decides what a unit compiles
     * to without being a file the build reads goes into the configuration key:
     * the compiler binary, the format version, the lane selection and each
     * lane's descriptor, and every root and pack directory in order.
     */
    if( !serve )
    {
        struct SSC_BuildOptions options;
        uint64_t key = ssc_hash_u64(SSC_HASH_SEED, SSVM_COMPILER_VERSION);

        key = ssc_hash_u64(key, SSC_BuildExecutableHash(argv[0]));
        for( i = 0; i < pack_count; i++ )
            key = ssc_hash_str(key, packs[i]);
        for( i = 0; i < component_root_count; i++ )
            key = ssc_hash_str(key, component_roots[i]);
        if( constants )
            key = ssc_hash_str(key, constants);
        key = ssc_hash_str(key, content_root);
        for( i = 0; i < source_root_count; i++ )
            key = ssc_hash_u64(ssc_hash_str(key, source_roots[i].dir), (uint64_t)source_roots[i].weak);
        for( i = 0; i < exclude_count; i++ )
            key = ssc_hash_str(key, excludes[i]);
        for( i = 0; i < lane_set.count; i++ )
        {
            const struct SSC_Lane* lane = &lane_set.lanes[i];

            key = ssc_hash_str(key, lane->name);
            key = ssc_hash_u64(key, (uint64_t)lane->enabled);
            key = ssc_hash_str(key, lane->constant);
        }

        /* The listed files by path, and each constant file by its stamp too:
         * the build tracks the scripts' own stamps, not a constant file's. */
        for( i = 0; i < source_file_count; i++ )
            key = ssc_hash_str(key, source_files[i]);
        for( i = 0; i < constant_file_count; i++ )
        {
            struct stat info;

            key = ssc_hash_str(key, constant_files[i]);
            if( stat(constant_files[i], &info) != 0 )
            {
                fprintf(stderr, "sscompile: --sources names %s, which is not a file\n",
                        constant_files[i]);
                return 2;
            }
            key = ssc_hash_u64(key, (uint64_t)info.st_size);
            key = ssc_hash_u64(key, (uint64_t)info.st_mtime);
        }

        memset(&options, 0, sizeof(options));
        options.out = out;
        options.source_files = (const char* const*)source_files;
        options.source_file_count = source_file_count;
        options.content_root = content_root;
        options.roots = source_roots;
        options.root_count = source_root_count;
        options.excludes = excludes;
        options.exclude_count = exclude_count;
        options.config_key = key;
        options.lanes = lanes_label;
        options.load_symbols = load_symbols;
        options.load_context = &sources;
        options.full = full;
        options.renumber = renumber;
        options.verbose = verbose;
        options.explain = explain;
        options.dry_run = dry_run;
        return SSC_BuildPack(&options);
    }

    SSC_SymbolsInit(&symbols);
    if( !load_symbols(&sources, &symbols) )
    {
        SSC_SymbolsFree(&symbols);
        return 1;
    }
    compiler = SSC_New(&symbols);
    assert(compiler);
    memset(&diag, 0, sizeof(diag));
    if( !SSC_CompileRoots(compiler, source_roots, source_root_count, excludes, exclude_count,
                          &diag) )
    {
        if( diag.file[0] )
            fprintf(stderr, "%s:%d: %s\n", diag.file, diag.line, diag.message);
        else
            fprintf(stderr, "sscompile: %s\n", diag.message);
        status = 1;
    }
    else if( !SSC_Write(compiler, out, &diag) )
    {
        fprintf(stderr, "sscompile: %s\n", diag.message);
        status = 1;
    }
    else
    {
        printf("compiled %d scripts to %s/script.dat\n", SSC_ScriptCount(compiler), out);
        if( SSC_AmbiguousNameCount(compiler) )
            printf("  %d bare name(s) resolved by namespace sort order alone\n",
                   SSC_AmbiguousNameCount(compiler));
    }

    if( !status && serve )
    {
        char request[1024], response[1024], temporary[1024], file[1024];
        snprintf(request, sizeof(request), "%s/compile.request", serve);
        snprintf(response, sizeof(response), "%s/compile.response", serve);
        snprintf(temporary, sizeof(temporary), "%s/compile.response.tmp", serve);
        FILE* ready = fopen(response, "w");
        if( ready ) { fputs("READY\n", ready); fclose(ready); }
        for( ;; )
        {
            FILE* input = fopen(request, "r");
            if( !input )
            {
#ifdef _WIN32
                Sleep(10);
#else
                struct timespec pause = {0, 10000000};
                nanosleep(&pause, NULL);
#endif
                continue;
            }
            if( !fgets(file, sizeof(file), input) ) file[0] = 0;
            fclose(input); remove(request);
            file[strcspn(file, "\r\n")] = 0;
            if( !strcmp(file, "quit") ) break;
            memset(&diag, 0, sizeof(diag));
            int ok = SSC_RecompileFile(compiler, file, &diag) && SSC_Write(compiler, out, &diag);
            FILE* reply = fopen(temporary, "w");
            if( reply )
            {
                fprintf(reply, "%s %s:%d %s\n", ok ? "OK" : "FAIL", diag.file, diag.line, diag.message);
                fclose(reply);
                rename(temporary, response);
            }
        }
    }

    SSC_Free(compiler);
    SSC_SymbolsFree(&symbols);
    return status;
}

/* The compiler's memory is the COMPILER group's: ToriMem_Shutdown's exit walk
 * proves a build freed everything it allocated (TORIRS_MEM_STRICT=1 makes a
 * leak fatal). */
/* Every `.constant` under `dir` (a world folder a `--sources` directory line
 * names), into `files`; a `.revision` folder below it is not entered. */
static void
collect_constants(
    const char* dir,
    char*** files,
    int* count)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;

    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[1400];
        struct stat st;
        size_t n = strlen(entry->d_name);

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( stat(path, &st) != 0 )
            continue;
        if( S_ISDIR(st.st_mode) )
        {
            if( !ContentRegister_IsRevisionDir(path) )
                collect_constants(path, files, count);
            continue;
        }
        if( n > 9 && strcmp(entry->d_name + n - 9, ".constant") == 0 )
        {
            *files = (char**)realloc(*files, (size_t)(*count + 1) * sizeof(**files));
            assert(*files);
            (*files)[*count] = strdup(path);
            assert((*files)[*count]);
            (*count)++;
        }
    }
    closedir(handle);
}

int
main(int argc, char** argv)
{
#ifdef _WIN32
    /* Every path the compiler builds and compares is '/'-separated (a lane's
     * script directories are recognised by prefix), and Windows tools hand it
     * '\' (Python's os.path.join in tools/build_packs.py): a base pack whose
     * --src read "...\server\scripts" took the lanes' scripts as its own and
     * failed 100 units. Its arguments are paths and names, so all are made
     * '/'. Windows accepts either separator. */
    for( int i = 1; i < argc; i++ )
        for( char* scan = argv[i]; *scan; scan++ )
            if( *scan == '\\' )
                *scan = '/';
#endif
    ToriMem_Init();
    int const rc = ssc_main_body(argc, argv);
    ToriMem_Shutdown();
    return rc;
}
