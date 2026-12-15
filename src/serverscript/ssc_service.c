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
#include "rscache_packsources.h"
#include "ssc.h"
#include "ssc_build.h"
#include "ssc_hash.h"
#include "ssvm_provider.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum
{
    SSC_CONFIG_MAX_PACKS = 64,
    SSC_CONFIG_MAX_COMPONENT_ROOTS = 64,
    SSC_CONFIG_MAX_SOURCE_ROOTS = 1,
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
    /* `--sources`: the world's pack folder lists the files; nothing is
     * walked. `.constant` files from script.packsources, `.dbtable` files
     * from dbtable.packsources (their columns), `.varp` files from
     * varp.packsources (their `wholewrite=` / `wholeread=` declarations),
     * `.varbit` files from varbit.packsources (which varp each varbit lives
     * in, and its bits: the carrier rule). */
    int listed;
    const char* const* constant_files;
    int constant_file_count;
    const char* const* dbtable_files;
    int dbtable_file_count;
    const char* const* varp_files;
    int varp_file_count;
    const char* const* varbit_files;
    int varbit_file_count;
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
    char pack_default[1024];
    char configs_default[1024];
    char** source_files;
    int source_file_count;
    char** constant_files;
    int constant_file_count;
    char** dbtable_files;
    int dbtable_file_count;
    char** varp_files;
    int varp_file_count;
    char** varbit_files;
    int varbit_file_count;
    /* The three record lists beside the script list (their paths: an edit of
     * any moves the configuration like the script list's own). */
    char dbtable_list[SSC_CONFIG_PATH];
    char varp_list[SSC_CONFIG_PATH];
    char varbit_list[SSC_CONFIG_PATH];
};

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

/* One `.packsources` file (rscache_packsources.h: the one reader, which
 * refuses a folder line, an `<official> -> <copy>` line, a file of another
 * kind and a file named twice), each listed file into `files[kind]` as a path
 * under the content root. */
static int
read_packsources(
    const char* list,
    const char* content_root,
    const char* const* tails,
    char*** const* files,
    int* const* counts,
    int tail_count,
    char* why,
    size_t why_size)
{
    struct RSCache_PackSources sources;

    if( !RSCache_PackSourcesRead(list, tails, tail_count, &sources, why, why_size) )
        return 0;
    for( int i = 0; i < sources.count; i++ )
    {
        char path[SSC_CONFIG_PATH];
        char*** into = files[sources.kinds[i]];
        int* count = counts[sources.kinds[i]];

        snprintf(path, sizeof(path), "%s/%s", content_root, sources.paths[i]);
        *into = (char**)realloc(*into, (size_t)(*count + 1) * sizeof(**into));
        assert(*into);
        (*into)[*count] = strdup(path);
        assert((*into)[*count]);
        (*count)++;
    }
    RSCache_PackSourcesFree(&sources);
    return 1;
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
    /* A listed world reads exactly its dbtable.packsources; `--src` walks. */
    for( i = 0; !sources->listed && i < sources->pack_count; i++ )
    {
        int loaded = SSC_SymbolsLoadDbTableDir(symbols, sources->packs[i]);

        if( loaded > 0 )
            dbcolumn_count += loaded;
    }
    for( i = 0; i < sources->dbtable_file_count; i++ )
        dbcolumn_count += SSC_SymbolsLoadDbTableFile(symbols, sources->dbtable_files[i]);
    if( sources->constants )
    {
        int loaded;

        constant_count = SSC_SymbolsLoadConstantDir(symbols, sources->constants);
        loaded = SSC_SymbolsLoadDbTableDir(symbols, sources->constants);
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
    /* A listed world: exactly the `.varbit` files its varbit.packsources
     * names (the revision's homes and `_unpack/all.varbit`, the world's own);
     * no folder's `all.varbit` is read. `--src`: each pack folder's. */
    for( i = 0; !sources->listed && i < sources->pack_count; i++ )
        SSC_SymbolsLoadVarbitBases(symbols, sources->packs[i]);
    for( i = 0; i < sources->varbit_file_count; i++ )
    {
        if( SSC_SymbolsLoadVarbitFile(symbols, sources->varbit_files[i]) < 0 )
        {
            snprintf(line, sizeof(line), "sscompile: varbit.packsources names %s, which does not open\n",
                     sources->varbit_files[i]);
            say(say_context, 1, line);
            return 0;
        }
    }
    if( sources->src )
        SSC_SymbolsLoadVarpDecls(symbols, sources->src);
    /* A listed world: every `.varp` its varp.packsources names, its own
     * included (read from one root alone, a world's own `.varp` files went
     * unread on 2026-12-12). */
    for( i = 0; i < sources->varp_file_count; i++ )
        SSC_SymbolsLoadVarpDeclFile(symbols, sources->varp_files[i]);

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
    for( int i = 0; i < config->dbtable_file_count; i++ )
        free(config->dbtable_files[i]);
    free(config->dbtable_files);
    for( int i = 0; i < config->varp_file_count; i++ )
        free(config->varp_files[i]);
    free(config->varp_files);
    for( int i = 0; i < config->varbit_file_count; i++ )
        free(config->varbit_files[i]);
    free(config->varbit_files);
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

    /* The lists (docs/PACK_REVCONFIG.md, "A pack's sources"): the script
     * list names the `.rs2` files and the `.constant` files they read; the
     * record lists beside it, dbtable.packsources, varp.packsources and
     * varbit.packsources, name the `.dbtable` files whose columns scripts
     * query, the `.varp` files whose `wholewrite=` / `wholeread=` the carrier
     * rule reads and the `.varbit` files that say which varps carry bits.
     * Nothing is walked. */
    if( sources_list )
    {
        static const char* const script_tails[] = { ".rs2", ".constant" };
        static const char* const dbtable_tails[] = { ".dbtable" };
        static const char* const varp_tails[] = { ".varp" };
        char*** const script_files[] = { &config->source_files, &config->constant_files };
        int* const script_counts[] = { &config->source_file_count, &config->constant_file_count };
        char*** const dbtable_files[] = { &config->dbtable_files };
        int* const dbtable_counts[] = { &config->dbtable_file_count };
        char*** const varp_files[] = { &config->varp_files };
        int* const varp_counts[] = { &config->varp_file_count };
        static const char* const varbit_tails[] = { ".varbit" };
        char*** const varbit_files[] = { &config->varbit_files };
        int* const varbit_counts[] = { &config->varbit_file_count };
        const char* slash = strrchr(sources_list, '/');
        int dir_length = slash ? (int)(slash - sources_list) : 1;
        const char* dir = slash ? sources_list : ".";

        if( config->given.constants )
        {
            config_fail(why, why_size, "--sources takes no --constants: the list names the constant files");
            SSC_BuildConfigFree(config);
            return NULL;
        }
        snprintf(config->dbtable_list, sizeof(config->dbtable_list), "%.*s/dbtable.packsources", dir_length,
                 dir);
        snprintf(config->varp_list, sizeof(config->varp_list), "%.*s/varp.packsources", dir_length, dir);
        snprintf(config->varbit_list, sizeof(config->varbit_list), "%.*s/varbit.packsources", dir_length,
                 dir);
        if( !read_packsources(sources_list, content_root, script_tails, script_files, script_counts, 2, why,
                              why_size) ||
            !read_packsources(config->dbtable_list, content_root, dbtable_tails, dbtable_files, dbtable_counts, 1,
                              why, why_size) ||
            !read_packsources(config->varp_list, content_root, varp_tails, varp_files, varp_counts, 1, why,
                              why_size) ||
            !read_packsources(config->varbit_list, content_root, varbit_tails, varbit_files, varbit_counts, 1,
                              why, why_size) )
        {
            SSC_BuildConfigFree(config);
            return NULL;
        }
        if( config->source_file_count == 0 )
        {
            config_fail(why, why_size, "--sources %s lists no script", sources_list);
            SSC_BuildConfigFree(config);
            return NULL;
        }
    }

    /* `--src`: the one walked root. A list has none. */
    if( config->src )
        config->source_roots[config->source_root_count++].dir = config->src;
    config->sources.packs = config->packs;
    config->sources.pack_count = config->pack_count;
    config->sources.component_roots = config->given_component_roots;
    config->sources.component_root_count = config->given.component_root_count;
    config->sources.constants = config->constants;
    config->sources.content_root = content_root;
    config->sources.src = config->src;
    config->sources.listed = sources_list != NULL;
    config->sources.constant_files = (const char* const*)config->constant_files;
    config->sources.constant_file_count = config->constant_file_count;
    config->sources.dbtable_files = (const char* const*)config->dbtable_files;
    config->sources.dbtable_file_count = config->dbtable_file_count;
    config->sources.varp_files = (const char* const*)config->varp_files;
    config->sources.varp_file_count = config->varp_file_count;
    config->sources.varbit_files = (const char* const*)config->varbit_files;
    config->sources.varbit_file_count = config->varbit_file_count;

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
    config->options.excludes = NULL;
    config->options.exclude_count = 0;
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
