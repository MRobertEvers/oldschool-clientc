/*
 * What to compile, from what the command line or the service is told: the
 * script list read, the default pack folders found, the symbol loader and the
 * configuration key (ssc_build.h, struct SSC_BuildConfig). One parser for
 * both, so the resident service and `sscompile` compile the same units with
 * the same `config` row (ssc_service.h). The resident build itself is in
 * ssc_build.c, beside the build it keeps.
 */

#include "ssc_service.h"

#include "content/content_register.h"
#include "mem/torirs_mem.h"
#include "rscache_nameids.h"
#include "ssc.h"
#include "ssc_build.h"
#include "ssc_hash.h"
#include "ssvm_provider.h"

#include <assert.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum
{
    SSC_CONFIG_MAX_PACKS = 64,
    SSC_CONFIG_MAX_COMPONENT_ROOTS = 64,
    SSC_CONFIG_MAX_SOURCE_ROOTS = 64,
    /* `<official> -> <copy>` lines of one `--sources` list. */
    SSC_CONFIG_MAX_REPLACED = 256,
    SSC_CONFIG_PATH = 1200,
};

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
    /* `--sources`: the `.constant` files the list names (no constant walk). */
    const char* const* constant_files;
    int constant_file_count;
    /* `--sources`: the directory lines after the first (`src`), each a root
     * whose `.varp` declarations count as `src`'s do (a world's own folder,
     * server/scripts/torirs/). */
    const char* const* extra_roots;
    int extra_root_count;
};

struct SSC_BuildConfig
{
    /* What it was parsed from, kept so it can be parsed again. */
    struct SSC_ServiceConfig given;
    char* given_strings[4 + SSC_CONFIG_MAX_PACKS + SSC_CONFIG_MAX_COMPONENT_ROOTS + 4];
    int given_string_count;
    const char* given_packs[SSC_CONFIG_MAX_PACKS];
    const char* given_component_roots[SSC_CONFIG_MAX_COMPONENT_ROOTS];

    struct SSC_BuildOptions options;
    struct SymbolSources sources;

    const char* src;
    const char* packs[SSC_CONFIG_MAX_PACKS];
    int pack_count;
    const char* constants;
    struct SSC_SourceRoot source_roots[SSC_CONFIG_MAX_SOURCE_ROOTS];
    int source_root_count;
    const char* excludes[SSC_CONFIG_MAX_REPLACED];
    int exclude_count;
    char replaced[SSC_CONFIG_MAX_REPLACED][2][1024];
    int replaced_count;
    char pack_default[1024];
    char configs_default[1024];
    char sources_src[SSC_CONFIG_PATH];
    char sources_roots[SSC_CONFIG_MAX_SOURCE_ROOTS][SSC_CONFIG_PATH];
    const char* sources_root_ptrs[SSC_CONFIG_MAX_SOURCE_ROOTS];
    int sources_root_count;
    char** source_files;
    int source_file_count;
    char** constant_files;
    int constant_file_count;
};

static int
path_exists(const char* path)
{
    struct stat info;

    return stat(path, &info) == 0;
}

static void
config_fail(
    char* why,
    size_t why_size,
    const char* fmt,
    ...)
{
    va_list args;

    va_start(args, fmt);
    vsnprintf(why, why_size, fmt, args);
    va_end(args);
}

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

static int
load_symbols(
    void* context,
    struct SSC_Symbols* symbols,
    SSC_Say say,
    void* say_context)
{
    const struct SymbolSources* sources = (const struct SymbolSources*)context;
    int symbol_count = 0;
    int component_count = 0;
    int constant_count = 0;
    int dbcolumn_count = 0;
    char line[512];
    int i;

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
            snprintf(line, sizeof(line), "sscompile: no symbol packs at %s (skipping)\n", sources->packs[i]);
            say(say_context, 1, line);
            continue;
        }
        symbol_count += loaded;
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
            snprintf(line, sizeof(line), "sscompile: no component indexes at %s (skipping)\n",
                     sources->component_roots[i]);
            say(say_context, 1, line);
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
            snprintf(line, sizeof(line), "sscompile: --sources names %s, which does not load\n",
                     sources->constant_files[i]);
            say(say_context, 1, line);
            return 0;
        }
        constant_count += loaded;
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
    snprintf(line, sizeof(line),
             "symbols: %d from packs, %d components, %d constants, %d db columns, "
             "%d carrier varp(s), %d whole-write exemption(s), %d whole-read\n",
             symbol_count, component_count, constant_count < 0 ? 0 : constant_count,
             dbcolumn_count < 0 ? 0 : dbcolumn_count, symbols->carrier_count, symbols->exempt_count,
             symbols->read_exempt_count);
    say(say_context, 0, line);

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
            snprintf(line, sizeof(line), "sscompile: %d symbol-table problem(s) — refusing to compile\n",
                     problems);
            say(say_context, 1, line);
            return 0;
        }
    }
    return 1;
}

static const char*
keep_string(
    struct SSC_BuildConfig* config,
    const char* text)
{
    char* copy;

    if( !text )
        return NULL;
    assert(config->given_string_count <
           (int)(sizeof(config->given_strings) / sizeof(config->given_strings[0])));
    copy = strdup(text);
    assert(copy);
#ifdef _WIN32
    /* As sscompile's main makes its arguments: every path the build spells
     * and compares is '/'-separated. */
    for( char* c = copy; *c; c++ )
    {
        if( *c == '\\' )
            *c = '/';
    }
#endif
    config->given_strings[config->given_string_count++] = copy;
    return copy;
}

void
SSC_BuildConfigFree(struct SSC_BuildConfig* config)
{
    if( !config )
        return;
    for( int i = 0; i < config->source_file_count; i++ )
        free(config->source_files[i]);
    free(config->source_files);
    for( int i = 0; i < config->constant_file_count; i++ )
        free(config->constant_files[i]);
    free(config->constant_files);
    for( int i = 0; i < config->given_string_count; i++ )
        free(config->given_strings[i]);
    free(config);
}

const struct SSC_ServiceConfig*
SSC_BuildConfigGiven(const struct SSC_BuildConfig* config)
{
    assert(config);
    return &config->given;
}

struct SSC_BuildOptions*
SSC_BuildConfigOptions(struct SSC_BuildConfig* config)
{
    assert(config);
    return &config->options;
}

const char* const*
SSC_BuildConfigConstantFiles(
    const struct SSC_BuildConfig* config,
    int* out_count)
{
    assert(config);
    assert(out_count);
    *out_count = config->constant_file_count;
    return (const char* const*)config->constant_files;
}

struct SSC_BuildConfig*
SSC_BuildConfigParse(
    const struct SSC_ServiceConfig* given,
    char* why,
    size_t why_size)
{
    struct SSC_BuildConfig* config;
    const char* content_root;
    const char* sources_list;
    int i;
    int j;

    assert(given);
    assert(why);
    assert(given->content_root);
    assert(given->state_dir);
    assert(given->pack_count <= SSC_CONFIG_MAX_PACKS);
    assert(given->component_root_count <= SSC_CONFIG_MAX_COMPONENT_ROOTS);

    why[0] = '\0';
    config = (struct SSC_BuildConfig*)calloc(1, sizeof(*config));
    assert(config);

    /* The given configuration, copied: the handle outlives the caller's
     * strings, and a changed script list is parsed again from it. */
    config->given = *given;
    config->given.content_root = keep_string(config, given->content_root);
    config->given.sources_list = keep_string(config, given->sources_list);
    config->given.src = keep_string(config, given->src);
    config->given.constants = keep_string(config, given->constants);
    config->given.state_dir = keep_string(config, given->state_dir);
    config->given.identity_file = keep_string(config, given->identity_file);
    config->given.argv0 = keep_string(config, given->argv0);
    for( i = 0; i < given->pack_count; i++ )
        config->given_packs[i] = keep_string(config, given->packs[i]);
    for( i = 0; i < given->component_root_count; i++ )
        config->given_component_roots[i] = keep_string(config, given->component_roots[i]);
    config->given.packs = config->given_packs;
    config->given.component_roots = config->given_component_roots;

    content_root = config->given.content_root;
    sources_list = config->given.sources_list;
    config->src = config->given.src;
    config->constants = config->given.constants;
    for( i = 0; i < given->pack_count; i++ )
        config->packs[config->pack_count++] = config->given_packs[i];

    /*
     * A directory line in `--sources` (`server/scripts/`, ending in `/`): every
     * script under it, as `--src` walks it (a `.revision` folder below is never
     * entered). The first one IS the `--src` root, with its
     * constants, so a list of just `server/scripts/` compiles exactly what
     * `--src server/scripts` does; a later one (`server/scripts/torirs/`, a
     * world's own folder) is one more source root, entered although marked,
     * because the list names it.
     */
    if( sources_list && !config->src )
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
                    int r = config->replaced_count;

                    while( end > p && (end[-1] == ' ' || end[-1] == '\t') )
                        end--;
                    *end = '\0';
                    while( *copy == ' ' || *copy == '\t' )
                        copy++;
                    if( r == SSC_CONFIG_MAX_REPLACED )
                    {
                        config_fail(why, why_size, "--sources %s: too many replacement lines", sources_list);
                        fclose(f);
                        SSC_BuildConfigFree(config);
                        return NULL;
                    }
                    snprintf(config->replaced[r][0], sizeof(config->replaced[0][0]), "%s/%s", content_root, p);
                    snprintf(config->replaced[r][1], sizeof(config->replaced[0][1]), "%s/%s", content_root, copy);
                    if( !path_exists(config->replaced[r][0]) || !path_exists(config->replaced[r][1]) ||
                        strcmp(p, copy) == 0 )
                    {
                        config_fail(why, why_size, "--sources %s: `%s -> %s`: both scripts must exist and differ",
                                    sources_list, p, copy);
                        fclose(f);
                        SSC_BuildConfigFree(config);
                        return NULL;
                    }
                    config->replaced_count++;
                    continue;
                }
                if( n < 2 || p[n - 1] != '/' )
                    continue;
                p[n - 1] = '\0';
                if( !config->src )
                {
                    snprintf(config->sources_src, sizeof(config->sources_src), "%s/%s", content_root, p);
                    config->src = config->sources_src;
                }
                else
                {
                    int r = config->sources_root_count;

                    if( r == SSC_CONFIG_MAX_SOURCE_ROOTS )
                    {
                        config_fail(why, why_size, "--sources %s: too many directory lines", sources_list);
                        fclose(f);
                        SSC_BuildConfigFree(config);
                        return NULL;
                    }
                    snprintf(config->sources_roots[r], sizeof(config->sources_roots[0]), "%s/%s", content_root, p);
                    collect_constants(config->sources_roots[r], &config->constant_files,
                                      &config->constant_file_count);
                    config->sources_root_count++;
                }
            }
            fclose(f);
        }
    }
    for( i = 0; i < config->replaced_count; i++ )
    {
        /* The copy is compiled by a directory line's walk, and only by one
         * that is not the official script's own: a copy outside every root,
         * or under the root that walks the official file and nothing else of
         * this list, would leave the script out or compile it twice. */
        int under = 0;

        for( j = 0; j < config->sources_root_count && !under; j++ )
        {
            size_t length = strlen(config->sources_roots[j]);

            under = strncmp(config->replaced[i][1], config->sources_roots[j], length) == 0 &&
                    config->replaced[i][1][length] == '/';
        }
        if( !under )
        {
            config_fail(why, why_size, "--sources %s: %s replaces %s and is under no directory line after the first",
                        sources_list, config->replaced[i][1], config->replaced[i][0]);
            SSC_BuildConfigFree(config);
            return NULL;
        }
        config->excludes[config->exclude_count++] = config->replaced[i][0];
    }
    /* `--sources` compiles exactly the listed set (docs/PACK_REVCONFIG.md,
     * "Nothing inherits"). It needs the content root the list is relative to. */
    if( sources_list && config->given.src )
    {
        config_fail(why, why_size, "--sources takes --content-root and no --src");
        SSC_BuildConfigFree(config);
        return NULL;
    }

    if( config->pack_count == 0 )
    {
        /*
         * Both levels of index, because a tree keeps them in different places:
         * its revision's folder, `pack/<rev>/` (RSCache_TreePackDir; there is
         * no pack/ root), names the archives of each cache index and holds our
         * name tables, and `configs/<rev>/` (RSCache_TreeConfigsDir) names the
         * records inside them.
         */
        if( !RSCache_TreePackDir(content_root, config->pack_default, sizeof(config->pack_default)) ||
            !RSCache_TreeConfigsDir(content_root, config->configs_default, sizeof(config->configs_default)) )
        {
            config_fail(why, why_size,
                        "%s/meta.ini names no [cache] rev_name, so the tree's pack and records folders "
                        "(pack/<rev_name>/, configs/<rev_name>/) are not known: pass --pack",
                        content_root);
            SSC_BuildConfigFree(config);
            return NULL;
        }
        config->packs[config->pack_count++] = config->pack_default;
        config->packs[config->pack_count++] = config->configs_default;
    }

    if( !config->constants )
        config->constants = config->src;

    /* The list: `.rs2` lines are the scripts, `.constant` lines the constants
     * they read. Any other line is the list being wrong. */
    if( sources_list )
    {
        FILE* f = fopen(sources_list, "r");
        char line[1024];

        if( !f )
        {
            config_fail(why, why_size, "--sources %s does not open", sources_list);
            SSC_BuildConfigFree(config);
            return NULL;
        }
        while( fgets(line, sizeof(line), f) )
        {
            char* p = line;
            size_t n;
            char path[SSC_CONFIG_PATH];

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
                config->source_files = (char**)realloc(
                    config->source_files, (size_t)(config->source_file_count + 1) * sizeof(char*));
                assert(config->source_files);
                config->source_files[config->source_file_count] = strdup(path);
                assert(config->source_files[config->source_file_count]);
                config->source_file_count++;
            }
            else if( n > 9 && strcmp(p + n - 9, ".constant") == 0 )
            {
                config->constant_files = (char**)realloc(
                    config->constant_files, (size_t)(config->constant_file_count + 1) * sizeof(char*));
                assert(config->constant_files);
                config->constant_files[config->constant_file_count] = strdup(path);
                assert(config->constant_files[config->constant_file_count]);
                config->constant_file_count++;
            }
            else
            {
                config_fail(why, why_size, "--sources %s: '%s' is neither a .rs2 nor a .constant", sources_list, p);
                fclose(f);
                SSC_BuildConfigFree(config);
                return NULL;
            }
        }
        fclose(f);
        if( config->source_file_count == 0 && !config->src )
        {
            config_fail(why, why_size, "--sources %s lists no script", sources_list);
            SSC_BuildConfigFree(config);
            return NULL;
        }
    }

    /* `--src` first, then a `--sources` list's other directory lines, in the
     * list's order. */
    if( config->src )
        config->source_roots[config->source_root_count++].dir = config->src;
    for( i = 0; i < config->sources_root_count; i++ )
    {
        if( config->source_root_count == SSC_CONFIG_MAX_SOURCE_ROOTS )
        {
            config_fail(why, why_size, "too many source roots");
            SSC_BuildConfigFree(config);
            return NULL;
        }
        config->source_roots[config->source_root_count++].dir = config->sources_roots[i];
    }
    config->sources.packs = config->packs;
    config->sources.pack_count = config->pack_count;
    config->sources.component_roots = config->given_component_roots;
    config->sources.component_root_count = config->given.component_root_count;
    config->sources.constants = config->constants;
    config->sources.content_root = content_root;
    config->sources.src = config->src;
    config->sources.constant_files = (const char* const*)config->constant_files;
    config->sources.constant_file_count = config->constant_file_count;
    for( i = 0; i < config->sources_root_count; i++ )
        config->sources_root_ptrs[i] = config->sources_roots[i];
    config->sources.extra_roots = config->sources_root_ptrs;
    config->sources.extra_root_count = config->sources_root_count;

    /*
     * Everything that decides what a unit compiles to without being a file the
     * build reads goes into the configuration key: the compiler binary, the
     * format version, and every root and pack directory in order.
     */
    {
        uint64_t key = ssc_hash_u64(SSC_HASH_SEED, SSVM_COMPILER_VERSION);
        uint64_t identity;

        if( config->given.identity_file )
        {
            int ok;

            identity = SSC_BuildFileHash(config->given.identity_file, &ok);
            if( !ok )
            {
                config_fail(why, why_size, "the compiler's identity file %s does not read",
                            config->given.identity_file);
                SSC_BuildConfigFree(config);
                return NULL;
            }
        }
        else
            identity = SSC_BuildExecutableHash(config->given.argv0);
        key = ssc_hash_u64(key, identity);
        for( i = 0; i < config->pack_count; i++ )
            key = ssc_hash_str(key, config->packs[i]);
        for( i = 0; i < config->given.component_root_count; i++ )
            key = ssc_hash_str(key, config->given_component_roots[i]);
        if( config->constants )
            key = ssc_hash_str(key, config->constants);
        key = ssc_hash_str(key, content_root);
        for( i = 0; i < config->source_root_count; i++ )
            key = ssc_hash_str(key, config->source_roots[i].dir);
        for( i = 0; i < config->exclude_count; i++ )
            key = ssc_hash_str(key, config->excludes[i]);
        /* The listed files by path, and each constant file by its stamp too:
         * the build tracks the scripts' own stamps, not a constant file's. */
        for( i = 0; i < config->source_file_count; i++ )
            key = ssc_hash_str(key, config->source_files[i]);
        for( i = 0; i < config->constant_file_count; i++ )
        {
            struct stat info;

            key = ssc_hash_str(key, config->constant_files[i]);
            if( stat(config->constant_files[i], &info) != 0 )
            {
                config_fail(why, why_size, "--sources names %s, which is not a file", config->constant_files[i]);
                SSC_BuildConfigFree(config);
                return NULL;
            }
            key = ssc_hash_u64(key, (uint64_t)info.st_size);
            key = ssc_hash_u64(key, (uint64_t)info.st_mtime);
        }
        config->options.config_key = key;
    }

    config->options.out = config->given.state_dir;
    config->options.source_files = (const char* const*)config->source_files;
    config->options.source_file_count = config->source_file_count;
    config->options.content_root = content_root;
    config->options.roots = config->source_roots;
    config->options.root_count = config->source_root_count;
    config->options.excludes = config->excludes;
    config->options.exclude_count = config->exclude_count;
    config->options.load_symbols = load_symbols;
    config->options.load_context = &config->sources;
    return config;
}

struct SSC_Service*
SSC_ServiceOpen(
    const struct SSC_ServiceConfig* config,
    uint32_t flags,
    const struct SSC_ServiceResult** out_result)
{
    char why[1400];
    struct SSC_BuildConfig* parsed;

    assert(config);
    assert(out_result);
    assert(config->content_root);
    assert(config->state_dir);
    assert(!config->sources_list != !config->src);

    parsed = SSC_BuildConfigParse(config, why, sizeof(why));
    if( !parsed )
    {
        *out_result = SSC_ResidentFailure(SSC_SERVICE_IO_ERROR, why);
        return NULL;
    }
    {
        static const struct SSC_BuildConfigCalls calls = {
            SSC_BuildConfigParse,
            SSC_BuildConfigOptions,
            SSC_BuildConfigGiven,
            SSC_BuildConfigFree,
        };

        return SSC_ResidentOpen(parsed, &calls, flags, out_result);
    }
}
