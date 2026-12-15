/*
 * sscompile — RuneScript source to script.dat / script.idx.
 *
 *   sscompile --src DIR --out DIR [--pack DIR]... [--component-root DIR]...
 *             [--constants DIR] [--content-root DIR] [--sources FILE]
 *
 * --src        directory of .rs2 sources, searched recursively
 * --out        where script.dat and script.idx are written
 * --pack       directory of id=name .pack files (defaults to the content
 *              tree's pack/<rev> and configs/<rev>).
 *              Repeatable, and later directories are loaded after earlier ones —
 *              a content tree splits its names between the ones the cache holds
 *              and the ones only the server has.
 * --component-root
 *              additional content roots holding interface member indexes. This is
 *              how a feature overlay contributes component symbols without
 *              leaking its records into the ordinary client walk.
 * --constants  root to search for .constant files (defaults to <src>)
 * --content-root
 *              the content tree (defaults to the nearest folder above <src>
 *              holding meta.ini: server/scripts/<rev>/ is three levels down)
 * --sources    a world's script list (pack/<world>/script.packsources): compile
 *              exactly the .rs2 files it names, with the .constant files it
 *              names, the .dbtable files of dbtable.packsources, the .varp
 *              declarations of varp.packsources and the .varbit records of
 *              varbit.packsources beside it; nothing is walked
 *              (docs/PACK_REVCONFIG.md, "A pack's sources")
 * --full       recompile every unit (the incremental build keeps the ids)
 * --verify-content  trust no size and mtime: hash every source and input,
 *              read every blob (what an unchanged mtime cannot prove)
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
 * Sources are compiled in sorted path order so script ids are stable across
 * machines. That matters more than it looks: a gosub is compiled to a script
 * *id*, so an unstable ordering silently repoints every call in the pack.
 *
 * The same build runs resident in the build service (ssc_service.h): this
 * program is its one-shot form, parsing its options with the service's parser.
 */

#include "mem/torirs_mem.h"
#include "ssc.h"
#include "ssc_build.h"
#include "ssc_service.h"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

/* The parser (ssc_service.c) is shared with the resident service, so a
 * service and this command compile the same units under the same key. */

enum
{
    SSC_MAIN_MAX_PACKS = 64,
    SSC_MAIN_MAX_COMPONENT_ROOTS = 64,
};

static void
usage(void)
{
    fprintf(stderr,
            "usage: sscompile --src DIR --out DIR [--pack DIR]... "
            "[--component-root DIR]... [--constants DIR] [--content-root DIR] "
            "[--serve DIR]\n"
            "                 [--sources FILE]  (a world's script.packsources: compile exactly the\n"
            "                                    .rs2 and .constant files it names, one path from\n"
            "                                    the content root per line, with the files of\n"
            "                                    dbtable.packsources, varp.packsources and\n"
            "                                    varbit.packsources beside it)\n"
            "                 [--full] [--verify-content] [--renumber] [--verbose] [--dry-run]\n"
            "                 [--explain FILE]\n");
}

static void
say_stdio(void* context, int to_stderr, const char* text)
{
    (void)context;
    fputs(text, to_stderr ? stderr : stdout);
}

static int
ssc_main_body(int argc, char** argv)
{
    const char* unchanged_stamp = NULL;
    int stamp_argc = 0;
    const char* src = NULL;
    const char* out = NULL;
    const char* packs[SSC_MAIN_MAX_PACKS];
    int pack_count = 0;
    const char* component_roots[SSC_MAIN_MAX_COMPONENT_ROOTS];
    int component_root_count = 0;
    const char* constants = NULL;
    const char* content_root = NULL;
    int full = 0;
    int verify_content = 0;
    int renumber = 0;
    int verbose = 0;
    int dry_run = 0;
    const char* explain = NULL;
    char content_root_default[1024];
    const char* serve = NULL;
    /* `--sources <file>`: the scripts to compile, one path per line relative
     * to the content root; nothing else is compiled. */
    const char* sources_list = NULL;
    struct SSC_ServiceConfig given;
    struct SSC_BuildConfig* config;
    struct SSC_BuildOptions* options;
    char why[1400];
    int i;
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
        else if( strcmp(argv[i], "--full") == 0 )
            full = 1;
        else if( strcmp(argv[i], "--verify-content") == 0 )
            verify_content = 1;
        else if( strcmp(argv[i], "--renumber") == 0 )
            renumber = 1;
        else if( strcmp(argv[i], "--verbose") == 0 )
            verbose = 1;
        else if( strcmp(argv[i], "--dry-run") == 0 )
            dry_run = 1;
        else if( strcmp(argv[i], "--explain") == 0 && i + 1 < argc )
            explain = argv[++i];
        else if( strcmp(argv[i], "--unchanged-stamp") == 0 && i + 2 == argc )
        {
            /* Last on the line: what precedes it heads the stamp. */
            unchanged_stamp = argv[++i];
            stamp_argc = i - 2;
        }
        else
        {
            usage();
            return 2;
        }
    }

    if( (!src && !sources_list) || !out )
    {
        usage();
        return 2;
    }
    /* `--sources` compiles exactly the listed set (docs/PACK_REVCONFIG.md,
     * "Nothing inherits"). It needs the content root the list is relative to. */
    if( sources_list && (!content_root || src) )
    {
        fprintf(stderr, "sscompile: --sources takes --content-root and no --src\n");
        return 2;
    }

    if( !content_root )
    {
        /* `--src` points at a revision's scripts, server/scripts/<rev>/
         * (docs/PACK_REVCONFIG.md, "Nothing inherits"): the tree root is the
         * nearest folder above it that holds meta.ini. */
        char up[1024];
        int depth;

        snprintf(up, sizeof(up), "%s", src);
        for( depth = 0; depth < 4; depth++ )
        {
            char meta[1100];
            FILE* f;

            if( strlen(up) + 4 >= sizeof(up) )
                break;
            strcat(up, "/..");
            snprintf(meta, sizeof(meta), "%s/meta.ini", up);
            f = fopen(meta, "r");
            if( f )
            {
                fclose(f);
                break;
            }
        }
        if( depth == 4 )
        {
            fprintf(stderr, "sscompile: no meta.ini above %s: pass --content-root\n", src);
            return 2;
        }
        snprintf(content_root_default, sizeof(content_root_default), "%s", up);
        content_root = content_root_default;
    }

    memset(&given, 0, sizeof(given));
    given.content_root = content_root;
    given.sources_list = sources_list;
    given.src = src;
    given.packs = packs;
    given.pack_count = pack_count;
    given.component_roots = component_roots;
    given.component_root_count = component_root_count;
    given.constants = constants;
    given.state_dir = out;
    given.argv0 = argv[0];
    config = SSC_BuildConfigParse(&given, why, sizeof(why));
    if( !config )
    {
        fprintf(stderr, "sscompile: %s\n", why);
        return 2;
    }
    options = SSC_BuildConfigOptions(config);

    /*
     * The incremental build, unless a --serve session wants the whole program in
     * memory to recompile against.
     */
    if( !serve )
    {
        options->full = full;
        options->verify_content = verify_content;
        options->renumber = renumber;
        options->verbose = verbose;
        options->explain = explain;
        options->dry_run = dry_run;
        options->unchanged_stamp = unchanged_stamp;
        options->stamp_argv = (const char* const*)(argv + 1);
        options->stamp_argc = stamp_argc;
        status = SSC_BuildPack(options);
        SSC_BuildConfigFree(config);
        return status;
    }

    {
        struct SSC_Symbols symbols;
        struct SSC_Compiler* compiler;
        struct SSC_Diag diag;

        SSC_SymbolsInit(&symbols);
        if( !options->load_symbols(options->load_context, &symbols, say_stdio, NULL) )
        {
            SSC_SymbolsFree(&symbols);
            SSC_BuildConfigFree(config);
            return 1;
        }
        compiler = SSC_New(&symbols);
        assert(compiler);
        memset(&diag, 0, sizeof(diag));
        if( !SSC_CompileRoots(compiler, options->roots, options->root_count, options->excludes,
                              options->exclude_count, &diag) )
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

        if( !status )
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
    }
    SSC_BuildConfigFree(config);
    return status;
}

/* The compiler's memory is the COMPILER group's: ToriMem_Shutdown's exit walk
 * proves a build freed everything it allocated (TORIRS_MEM_STRICT=1 makes a
 * leak fatal). */
int
main(int argc, char** argv)
{
#ifdef _WIN32
    /* Every path the compiler builds and compares is '/'-separated (an
     * excluded script is recognised by prefix), and Windows tools hand it
     * '\' (Python's os.path.join in tools/build_packs.py). Its arguments are
     * paths and names, so all are made '/'. Windows accepts either
     * separator. */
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
