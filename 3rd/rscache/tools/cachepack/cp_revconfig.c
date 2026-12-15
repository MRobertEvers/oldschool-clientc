/*
 * `cachepack pack --revconfig`: see cp_revconfig.h for the contract.
 */
#include "cp_revconfig.h"
#include "cp_merge.h"
#include "cp_organize.h"
#include "cp_exact.h"
#include "cp_assets.h"
#include "cp_incremental.h"
#include "cp_prevbuild.h"
#include "cp_records.h"
#include "tool_profile.h"
#include "tool_posix_compat.h"

#include "archive.h"
#include "cache_edit.h"
#include "filelist.h"
#include "checksum.h"
#include "cs2/cs2_names.h"
#include "dat2disk.h"
#include "dat2overlay.h"
#include "reference_table.h"
#include "rscache_packbuild.h"
#include "rscache_serverpack.h"

#include <assert.h>
#include <limits.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define RV_MAX_ROOTS 16

/* What cp_rev_open read from [sources]. */
static struct
{
    char roots[RV_MAX_ROOTS][512];
    int root_count;
    char base[1024];
    int open;
    /* `[ids] wide` (docs/PACK_REVCONFIG.md, "Wide ids on the client"): the
     * set ctx->profile encodes with, and the plain profile the base cache's
     * records are laid out in. */
    uint32_t wide;
    struct RSCache plain;
} g_rv;

static int
rv_fail(
    struct RSCache_PackRevError* err,
    const char* file,
    int line,
    const char* fmt,
    ...)
{
    va_list args;

    if( err->message[0] )
        return 0; /* the first error is the one worth reading */
    snprintf(err->file, sizeof(err->file), "%s", file ? file : "");
    err->line = line;
    va_start(args, fmt);
    vsnprintf(err->message, sizeof(err->message), fmt, args);
    va_end(args);
    return 0;
}

/* [section] key, or NULL. */
static const struct RSCache_PackRevValue*
rv_value(
    const struct RSCache_PackRevConfig* config,
    const char* section,
    const char* key)
{
    int at = RSCache_PackRevValueNext(config, section, key, -1);

    return at < 0 ? NULL : &config->values[at];
}

/* A carried path, relative to the revconfig that stated it. */
static void
rv_path(
    const struct RSCache_PackRevValue* value,
    const char* text,
    char* out,
    size_t out_size)
{
    if( text[0] == '/' || (text[0] && text[1] == ':') )
        snprintf(out, out_size, "%s", text);
    else
        snprintf(out, out_size, "%s/%s", value->dir, text);
}

/* Whitespace-separated words of `text` into `out`; returns the count or -1. */
static int
rv_words(
    const char* text,
    char* out,
    size_t word_size,
    int capacity)
{
    int count = 0;

    while( *text )
    {
        size_t length = 0;

        while( *text && isspace((unsigned char)*text) )
            text++;
        if( !*text )
            break;
        while( text[length] && !isspace((unsigned char)text[length]) )
            length++;
        if( count == capacity || length >= word_size )
            return -1;
        memcpy(out + (size_t)count * word_size, text, length);
        out[(size_t)count * word_size + length] = '\0';
        count++;
        text += length;
    }
    return count;
}

/* `path` with its `.` and `dir/..` segments folded, lexically (no file
 * system): two spellings of one walked file compare equal. */
static void
rv_normalize(
    const char* path,
    char* out,
    size_t out_size)
{
    char copy[1024];
    const char* parts[128];
    int count = 0;
    int absolute = path[0] == '/';
    size_t at = 0;

    snprintf(copy, sizeof(copy), "%s", path);
    for( char* p = copy; *p; p++ )
        if( *p == '\\' )
            *p = '/';
    for( char* part = strtok(copy, "/"); part; part = strtok(NULL, "/") )
    {
        if( strcmp(part, ".") == 0 )
            continue;
        if( strcmp(part, "..") == 0 && count > 0 && strcmp(parts[count - 1], "..") != 0 )
        {
            count--;
            continue;
        }
        assert(count < 128);
        parts[count++] = part;
    }
    out[0] = '\0';
    if( absolute )
        at = (size_t)snprintf(out, out_size, "/");
    for( int i = 0; i < count && at < out_size; i++ )
        at += (size_t)snprintf(out + at, out_size - at, "%s%s", i ? "/" : "", parts[i]);
}

/*
 * The asset names are the revision's own: what its pack files state (the
 * revconfig's indexes), never `<content>/pack/*.pack`. cp_names_load reads
 * those for an unpacked tree; here they are replaced, so the scripts' names
 * and a callee compiled from the tree (cs2_compile_from_tree) come from the
 * same lines the build packs, file("...") and hashname/hashcode included.
 * Nothing inherits: an
 * index the revision lists no group of has no names.
 */
static void
rv_asset_names(
    struct CP_Ctx* ctx,
    const struct RSCache_PackRevConfig* config)
{
    for( int i = 0; i < CP_ASSET_COUNT; i++ )
    {
        const struct CP_Asset* asset = cp_asset((enum CP_AssetId)i);
        struct LC_Pack* pack = &ctx->names.asset_packs[i];
        int table_id = RSCache_Dat2DiskTableId(ctx->cache.disk, asset->table);

        lc_pack_free(pack);
        memset(pack, 0, sizeof(*pack));
        snprintf(pack->type, sizeof(pack->type), "%s", asset->filler);
        if( table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT )
            continue;
        for( int x = 0; x < config->index_count; x++ )
        {
            const struct RSCache_PackRevIndex* index = &config->indexes[x];

            if( (int)index->id != table_id )
                continue;
            for( int g = 0; g < index->group_count; g++ )
            {
                const struct RSCache_PackRevGroup* group = &index->groups[g];
                int set = lc_pack_set(pack, (int)group->id, group->name);

                assert(set);
                if( group->file )
                {
                    set = lc_pack_set_file(pack, (int)group->id, group->file);
                    assert(set);
                }
                /* The spelling a script's graphic reference uses when the
                 * name hash is not the name's ("sworddecor,1"). */
                if( group->hash == RSCACHE_PACKLINE_HASH_NAME )
                {
                    set = lc_pack_set_hashname(pack, (int)group->id, group->hashname);
                    assert(set);
                }
                else if( group->hash == RSCACHE_PACKLINE_HASH_CODE )
                {
                    set = lc_pack_set_hashcode(pack, (int)group->id, (int)group->hashcode);
                    assert(set);
                }
                (void)set;
            }
        }
    }
}

int
cp_rev_open(
    struct CP_Ctx* ctx,
    const struct RSCache_PackRevConfig* config,
    const char* base_override,
    const char* rev_override,
    struct RSCache_PackRevError* err)
{
    const struct RSCache_PackRevValue* content = rv_value(config, "sources", "content");
    const struct RSCache_PackRevValue* base = rv_value(config, "sources", "base");
    /* One rule for the base cache: the revconfig never names one. A pack is
     * given it (`--base`, `torirspack build --base`); an exact pack reads none
     * (ctx->rev_empty_base, set by --exact). */
    const struct RSCache_PackRevValue* rev = rv_value(config, "sources", "rev");
    const struct RSCache_PackRevValue* configs = rv_value(config, "sources", "configs");
    const struct RSCache_PackRevValue* client = rv_value(config, "sources", "client");
    const struct RSCache_PackRevValue* registers = rv_value(config, "sources", "registers");
    const struct RSCache_PackRevValue* server_keys = rv_value(config, "sources", "server_keys");
    const struct RSCache_PackRevValue* keys = rv_value(config, "sources", "keys");
    const struct RSCache_PackRevValue* statements = rv_value(config, "sources", "statements");
    const struct RSCache_PackRevValue* client_keys = rv_value(config, "sources", "client_keys");
    const struct RSCache_PackRevValue* names_at = rv_value(config, "sources", "names");
    const char* rev_name;

    assert(ctx);
    assert(config);
    assert(err);
    assert(!g_rv.open);
    memset(err, 0, sizeof(*err));
    memset(&g_rv, 0, sizeof(g_rv));
    cp_exact_stated_drop();

    if( !content )
        return rv_fail(err, config->path, 0, "[sources] content is not stated");
    if( !configs )
        return rv_fail(err, config->path, 0, "[sources] configs is not stated");
    if( base )
        return rv_fail(err, base->revconfig, base->line,
                       "[sources] base: a revconfig names no base cache (pass --base to a "
                       "pack; --exact reads none)");
    /* An exact build (ctx->rev_empty_base) reads no base: every group and
     * table is re-stated from the revision's statements afterwards. */
    assert(!(ctx->rev_empty_base[0] && base_override));
    if( !ctx->rev_empty_base[0] && !base_override )
        return rv_fail(err, config->path, 0, "no base cache: pass --base (or --exact)");
    rev_name = rev_override ? rev_override : (rev ? rev->value : NULL);
    if( !rev_name || !rev_name[0] )
        return rv_fail(err, config->path, 0, "[sources] rev is not stated (or pass --rev)");

    /* The client half is what the group lines name, and nothing else: a
     * type's client records are the records its client tables hold, each the
     * body beside its table (cp_pack.c). There is no switch for it. */
    if( client )
        return rv_fail(err, client->revconfig, client->line,
                       "[sources] client: no such key (the client is what the group lines' "
                       "tables name)");
    ctx->client_pure = 1;

    rv_path(content, content->value, ctx->srcdir, sizeof(ctx->srcdir));
    /* This revision's statements (cp_exact.h, the sprite encodings, the long
     * script vars) sit beside its pack files: the revconfig's own folder. */
    {
        const char* slash = strrchr(config->path, '/');

        if( slash )
            snprintf(ctx->statedir, sizeof(ctx->statedir), "%.*s", (int)(slash - config->path),
                     config->path);
        else
            snprintf(ctx->statedir, sizeof(ctx->statedir), ".");
    }
    /* `statements = <dir>`: a world over a revision's cache reads that
     * revision's statements (its sprite encodings, long script vars), not
     * its own folder's: pack/torirs names ../osrs243. */
    if( statements && statements->value[0] )
        rv_path(statements, statements->value, ctx->statedir, sizeof(ctx->statedir));
    /* `client_keys = <file>`: the client keys server sections still state,
     * the debt the owner has not ruled on (cp_pack.c client_keys_check). */
    ctx->client_keys_on = 0;
    {
        const char* write = getenv("CACHEPACK_CLIENT_KEYS_WRITE");

        snprintf(ctx->client_keys_write, sizeof(ctx->client_keys_write), "%s",
                 write ? write : "");
    }
    if( client_keys && client_keys->value[0] && !ctx->client_keys_write[0] )
    {
        FILE* f;
        char line[1024];

        rv_path(client_keys, client_keys->value, ctx->client_keys_path,
                sizeof(ctx->client_keys_path));
        f = fopen(ctx->client_keys_path, "r");
        if( !f )
            return rv_fail(err, client_keys->revconfig, client_keys->line,
                           "[sources] client_keys: %s does not open", ctx->client_keys_path);
        while( fgets(line, sizeof(line), f) )
        {
            size_t n = strcspn(line, "\r\n");

            line[n] = '\0';
            if( n == 0 || line[0] == ';' || (line[0] == '/' && line[1] == '/') )
                continue;
            {
                char* eq = strstr(line, " = ");

                if( !eq )
                {
                    fclose(f);
                    return rv_fail(err, ctx->client_keys_path, ctx->client_key_count + 1,
                                   "`%s` names no cache value: each entry is `<type> <key> "
                                   "<record> = <the cache's value>`",
                                   line);
                }
                *eq = '\0';
                ctx->client_key_values =
                    realloc(ctx->client_key_values,
                            (size_t)(ctx->client_key_count + 1) * sizeof(*ctx->client_key_values));
                assert(ctx->client_key_values);
                ctx->client_key_values[ctx->client_key_count] = strdup(eq + 3);
                assert(ctx->client_key_values[ctx->client_key_count]);
            }
            ctx->client_keys = realloc(ctx->client_keys, (size_t)(ctx->client_key_count + 1) *
                                                            sizeof(*ctx->client_keys));
            assert(ctx->client_keys);
            ctx->client_keys[ctx->client_key_count] = strdup(line);
            assert(ctx->client_keys[ctx->client_key_count]);
            if( ctx->client_key_count > 0 &&
                strcmp(ctx->client_keys[ctx->client_key_count - 1], line) >= 0 )
            {
                fclose(f);
                return rv_fail(err, ctx->client_keys_path, ctx->client_key_count + 1,
                               "`%s` is not after `%s`: the list is sorted, each entry once",
                               line, ctx->client_keys[ctx->client_key_count - 1]);
            }
            ctx->client_key_count++;
        }
        fclose(f);
        ctx->client_key_hits = calloc((size_t)ctx->client_key_count + 1, 1);
        assert(ctx->client_key_hits);
        ctx->client_keys_on = 1;
    }
    /* `keys = <file>`: the revision's map keys, where it states them; else
     * `5_maps.xteas.json` beside its pack files, when there is one. */
    if( keys && keys->value[0] )
        rv_path(keys, keys->value, ctx->keys_file, sizeof(ctx->keys_file));
    /* `registers = <dir>`: the tree whose fields/<type>.ini are the registers,
     * when `content` holds none (an asset tree unpacked from a cache).
     * `server_keys = optional`: that tree's records state no server key. */
    if( registers )
        rv_path(registers, registers->value, ctx->fields_root, sizeof(ctx->fields_root));
    if( server_keys )
    {
        if( strcmp(server_keys->value, "optional") != 0 &&
            strcmp(server_keys->value, "stated") != 0 )
            return rv_fail(err, server_keys->revconfig, server_keys->line,
                           "[sources] server_keys: `stated` (every record states every server "
                           "key, the default) or `optional`");
        ctx->server_keys_optional = strcmp(server_keys->value, "optional") == 0;
    }
    if( ctx->rev_empty_base[0] )
        snprintf(g_rv.base, sizeof(g_rv.base), "%s", ctx->rev_empty_base);
    else
        snprintf(g_rv.base, sizeof(g_rv.base), "%s", base_override);

    g_rv.root_count = rv_words(configs->value, &g_rv.roots[0][0], sizeof(g_rv.roots[0]),
                               RV_MAX_ROOTS);
    if( g_rv.root_count < 1 )
        return rv_fail(err, configs->revconfig, configs->line,
                       "[sources] configs: 1..%d roots under the content tree", RV_MAX_ROOTS);

    if( !tool_resolve_profile(rev_name, NULL, NULL, NULL, NULL, &ctx->profile) )
        return rv_fail(err, rev ? rev->revconfig : config->path, rev ? rev->line : 0,
                       "%s is not a cachepack profile", rev_name);
    snprintf(ctx->rev_name, sizeof(ctx->rev_name), "%s", rev_name);
    /* `names = revision`: the revision shares the tree's asset folders and
     * keeps its own names (pack files, member indexes, records, meta.ini) in
     * pack/<rev>/ and configs/<rev>/ (cp_tree_dir). `tree`, the default: the
     * tree's pack/ and configs/ are this revision's. */
    if( names_at && strcmp(names_at->value, "revision") != 0 &&
        strcmp(names_at->value, "tree") != 0 )
        return rv_fail(err, names_at->revconfig, names_at->line,
                       "[sources] names = %s: `tree` or `revision`", names_at->value);
    cp_tree_names_revision(names_at && strcmp(names_at->value, "revision") == 0 ? rev_name
                                                                                : NULL);
    /* `tree`: the tree's pack files and names are its revision's folder,
     * pack/<rev>/ (there is no pack/ root). */
    cp_tree_rev(ctx->srcdir, rev_name);
    if( ctx->rev_empty_base[0] )
    {
        if( !tool_dat2_create(g_rv.base) )
            return rv_fail(err, g_rv.base, 0, "cannot create the empty stand-in cache");
    }
    else if( !cp_check_base_identity(ctx->srcdir, g_rv.base) )
        return rv_fail(err, g_rv.base, 0, "is not the cache %s/meta.ini was unpacked from",
                       ctx->srcdir);
    if( !cp_names_load(&ctx->names, ctx->srcdir) )
        return rv_fail(err, ctx->srcdir, 0, "the names did not load (see above)");
    g_rv.open = 1;
    /* A world's own name tables: the `<type>.names` in a configs root marked
     * `.revision` (configs/torirs/), beside the records the world states.
     * Its pins are the records its client ships; its unpinned names are its
     * own server-only records, numbered after the tree's. Exactly the tables
     * the layout names, never a folder's listing (every pack names its
     * sources): a pack line's `../../configs/<world>/<type>.names`, or the
     * split tools/pack_revconfig_init.py made of one,
     * `tables/<world>.<type>.client.names` / `.server.names`, which stands
     * for the world root's `<type>.names`. Per root in [sources] order, its
     * types by name. */
    for( int r = 0; r < g_rv.root_count; r++ )
    {
        char dir[1100];
        char marker[1200];
        struct stat st;
        const char* world = strrchr(g_rv.roots[r], '/');
        char* tables[CP_TYPE_COUNT];
        const struct RSCache_PackRevTable* named[CP_TYPE_COUNT];
        int table_count = 0;

        world = world ? world + 1 : g_rv.roots[r];
        snprintf(dir, sizeof(dir), "%s/%s", ctx->srcdir, g_rv.roots[r]);
        snprintf(marker, sizeof(marker), "%s/.revision", dir);
        if( stat(marker, &st) != 0 )
            continue;
        for( int t = 0; t < config->type_count; t++ )
        {
            const struct RSCache_PackRevType* type = config->types[t];
            const struct RSCache_PackRevTable* first = NULL;
            char own[600];
            char split[600];
            size_t own_length;
            size_t split_length;

            snprintf(own, sizeof(own), "/%s/%s.names", g_rv.roots[r], type->name);
            snprintf(split, sizeof(split), "/tables/%s.%s.", world, type->name);
            own_length = strlen(own);
            split_length = strlen(split);
            for( int k = 0; k < type->table_count && !first; k++ )
            {
                const char* path = type->tables[k].path;
                size_t length = strlen(path);

                if( length > own_length && strcmp(path + length - own_length, own) == 0 )
                    first = &type->tables[k];
                else if( strstr(path, split) &&
                         (strcmp(strstr(path, split) + split_length, "client.names") == 0 ||
                          strcmp(strstr(path, split) + split_length, "server.names") == 0) )
                {
                    char source[1400];

                    /* A split of the world's table: its source is in the one
                     * world root that holds it (configs/<world>/, not
                     * server/scripts/<world>/). */
                    snprintf(source, sizeof(source), "%s/%s.names", dir, type->name);
                    if( stat(source, &st) == 0 )
                        first = &type->tables[k];
                }
            }
            if( !first )
                continue;
            assert(table_count < CP_TYPE_COUNT);
            tables[table_count] = type->name;
            named[table_count] = first;
            table_count++;
        }
        /* By type name, the order the folder's listing gave them. */
        for( int a = 1; a < table_count; a++ )
        {
            for( int b = a; b > 0 && strcmp(tables[b - 1], tables[b]) > 0; b-- )
            {
                char* swap_name = tables[b];
                const struct RSCache_PackRevTable* swap_table = named[b];

                tables[b] = tables[b - 1];
                named[b] = named[b - 1];
                tables[b - 1] = swap_name;
                named[b - 1] = swap_table;
            }
        }
        for( int t = 0; t < table_count; t++ )
        {
            char path[1400];

            snprintf(path, sizeof(path), "%s/%s.names", dir, tables[t]);
            if( stat(path, &st) != 0 )
                return rv_fail(err, named[t]->pack, named[t]->pack_line,
                               "names %s's table %s, which is not a file", tables[t], path);
            if( !cp_names_load_world_table(&ctx->names, ctx->srcdir, tables[t], path) )
                return rv_fail(err, named[t]->pack, named[t]->pack_line,
                               "%s: the world's name table does not load (see above)", path);
        }
    }
    if( !tool_dat2_open(g_rv.base, &ctx->profile, &ctx->cache) )
        return rv_fail(err, g_rv.base, 0, "the base cache does not open");
    ctx->cache_open = true;

    /* `[ids] wide`: every line counts. The base cache stays read in its own
     * (Jagex) layout; what this output writes uses the wide forms. */
    g_rv.plain = ctx->profile;
    g_rv.wide = 0;
    /* Stated, always: `none` or a set (no optional keys). */
    if( RSCache_PackRevValueNext(config, "ids", "wide", -1) < 0 )
        return rv_fail(err, config->path, 0,
                       "[ids] wide is not stated: every pack revconfig says `wide = none` or "
                       "names its set");
    for( int at = RSCache_PackRevValueNext(config, "ids", "wide", -1); at >= 0;
         at = RSCache_PackRevValueNext(config, "ids", "wide", at) )
    {
        const struct RSCache_PackRevValue* line = &config->values[at];
        uint32_t mask = 0;
        char bad[64];

        if( !RSCache_WideParse(line->value, &mask, bad, sizeof(bad)) )
            return rv_fail(err, line->revconfig, line->line,
                           "[ids] wide: %s has no wide form (wide types: loc npc obj, or all)", bad);
        g_rv.wide |= mask;
        if( !RSCache_ProfileWiden(&ctx->profile, g_rv.wide) )
            return rv_fail(err, line->revconfig, line->line,
                           "[ids] wide: %s has no wide forms (only osrs243 does)", rev_name);
    }
    snprintf(ctx->cache_dir, sizeof(ctx->cache_dir), "%s", g_rv.base);
    rv_asset_names(ctx, config);
    /* After the base opened (its own xteas.json loads with it): the keys the
     * revision states are the ones its squares are packed under. */
    if( !cp_exact_keys_pack(ctx) )
        return rv_fail(err, keys ? keys->revconfig : config->path, keys ? keys->line : 0,
                       "the map keys do not load");

    /* The record files: what the world's lists name (pack/<world>/
     * <type>.packsources beside the layout, and script.packsources'
     * constants). Nothing is walked; the first `[sources] configs` root is
     * only the export's rank. */
    {
        const char* slash = strrchr(config->path, '/');
        const char* back = strrchr(config->path, '\\');
        char listdir[1100];
        char why[1400];

        if( back && (!slash || back > slash) )
            slash = back;
        snprintf(listdir, sizeof(listdir), "%.*s", slash ? (int)(slash - config->path) : 1,
                 slash ? config->path : ".");
        if( !cp_walk_listed(&ctx->walk, ctx->srcdir, listdir, g_rv.roots[0], why, sizeof(why)) )
            return rv_fail(err, config->path, 0, "%s", why);
        {
            char revision_root[1200];

            snprintf(revision_root, sizeof(revision_root), "%s/server/scripts/%s", ctx->srcdir,
                     rev_name);
            cp_merge_organized_set(ctx->walk.organized_mask, revision_root);
        }
        snprintf(ctx->world_dir, sizeof(ctx->world_dir), "%s", listdir);
    }

    cp_constants_load(ctx);
    printf("Typed %d param(s) from the tree\n", cp_param_types_load(ctx));
    return 1;
}

void
cp_rev_close(struct CP_Ctx* ctx)
{
    if( !ctx || !g_rv.open )
        return;
    cp_cs2_states_drop();
    cp_merge_stash_free();
    if( ctx->cache_open )
        tool_dat2_close(&ctx->cache);
    ctx->cache_open = false;
    cp_walk_free(&ctx->walk);
    cp_merge_organized_set(0, "");
    cp_client_crcs_drop();
    ctx->world_dir[0] = '\0';
    cp_names_free(&ctx->names);
    /* What the open loaded beside the names: the `^constants`, the param
     * types, the entry kinds of the walk, and the registers read on first use. */
    for( int i = 0; i < ctx->constants_count; i++ )
        free(ctx->constants[i].name);
    free(ctx->constants);
    ctx->constants = NULL;
    ctx->constants_count = 0;
    ctx->constants_capacity = 0;
    ctx->constants_loaded = 0;
    free(ctx->param_types);
    ctx->param_types = NULL;
    ctx->param_types_count = 0;
    free(ctx->param_types_wide);
    ctx->param_types_wide = NULL;
    ctx->param_types_wide_count = 0;
    RSCache_EntryKindsFree(ctx->entry_kinds);
    ctx->entry_kinds = NULL;
    cp_ctx_fields_free(ctx);
    g_rv.open = 0;
}

/* ---- one index, prepared before PackBuild asks for its groups ---------- */

struct rv_group
{
    int ready;
    /* Whole: the stored bytes (container, maybe a trailer). */
    uint8_t* whole;
    uint32_t whole_size;
    /* Files: a config type's records, ascending. */
    int file_count;
    uint32_t* file_ids;
    uint8_t** file_data;
    uint32_t* file_sizes;
    /* Set where the version is not the replayed table's (Dat2Edit's rule). */
    int has_version;
    uint32_t version;
    /* What open_group hands PackBuild for a whole group. */
    uint32_t* child_ids;
    int32_t* child_hashes;
    /* The previous generation's group as it is (a partial build's group
     * taken whole): PackBuild copies its entry, nothing is read or written
     * (RSCache_PackSource.inherit). */
    int inherit;
};

struct rv_build
{
    struct CP_Ctx* ctx;
    const struct RSCache_PackRevConfig* config;
    int output;
    uint32_t bit;
    const struct RSCache_PackRevIndex* index;
    int table_id;
    struct RSCache_ReferenceTable* table;
    int passes;
    struct rv_group* groups;
    int ok;
    struct RSCache_PackRevError pending;
    /* Layout records the output lists with no record in the tree or the base. */
    int listed_absent;
    /* The configs index was taken whole from the previous build: the
     * client-keys check has no hits to count (it passed on the same reads). */
    int configs_reused;
    /* rv_prepare_configs made each type's unit (a following build's per-type
     * reuse); rv_note_config_groups makes the raw groups'. */
    int types_recorded;
    /* This index is the client scripts' (it reads the stand-in's configs):
     * each built group notes the config names its compile asked for. */
    int scripts_index;
    int groups_whole;
    int groups_files;
    /* A partial build's previous generation (CP_Ctx.exact_previous), opened
     * on first use: its tables say which groups can be inherited. */
    struct RSCache_Dat2Disk* previous;
    int previous_tried;
    int groups_inherited;
};

/* The previous generation's table of the index being prepared, when the
 * build is partial (only then is a group inherited); NULL otherwise. */
static const struct RSCache_ReferenceTable*
rv_previous_table_of(
    struct rv_build* b,
    int table_id)
{
    if( !b->ctx->gen_partial || !b->ctx->exact_previous[0] )
        return NULL;
    if( !b->previous_tried )
    {
        b->previous_tried = 1;
        cp_track_suspend();
        b->previous = RSCache_Dat2DiskOpenReadOnlyLazy(b->ctx->exact_previous);
        cp_track_resume();
    }
    if( !b->previous )
        return NULL;
    return RSCache_Dat2DiskReferenceTable(b->previous, table_id);
}

/* A group taken whole from the previous build, which the previous
 * generation lists: inherited instead of read. */
static int
rv_inheritable(
    struct rv_build* b,
    int group_id)
{
    const struct RSCache_ReferenceTable* previous;

    /* The client scripts' compile may read an earlier script back from the
     * stand-in: those are taken whole, as before. */
    if( b->scripts_index )
        return 0;
    previous = rv_previous_table_of(b, b->table_id);
    return previous && RSCache_ReferenceTableHasArchive(previous, group_id);
}

static const struct RSCache_ReferenceTable*
rv_previous_table(
    void* opaque,
    const struct RSCache_PackRevIndex* index)
{
    return rv_previous_table_of(opaque, (int)index->id);
}

static int
rv_inherit(
    void* opaque,
    const struct RSCache_PackBuildRef* ref);

static void
rv_group_release(struct rv_group* g)
{
    free(g->whole);
    /* A group taken whole has file ids and no file bodies (rv_reuse_configs). */
    for( int i = 0; g->file_data && i < g->file_count; i++ )
        free(g->file_data[i]);
    free(g->file_ids);
    free(g->file_data);
    free(g->file_sizes);
    free(g->child_ids);
    free(g->child_hashes);
    memset(g, 0, sizeof(*g));
}

static void
rv_index_release(struct rv_build* b)
{
    if( b->groups )
    {
        for( int i = 0; i < b->index->group_count; i++ )
            rv_group_release(&b->groups[i]);
    }
    free(b->groups);
    b->groups = NULL;
    b->index = NULL;
    b->table = NULL;
    b->passes = 0;
}

static int
rv_read_file(
    const char* path,
    uint8_t** out,
    uint32_t* out_size)
{
    FILE* in = fopen(path, "rb");
    long size;
    uint8_t* data;

    if( !in )
        return 0;
    fseek(in, 0, SEEK_END);
    size = ftell(in);
    fseek(in, 0, SEEK_SET);
    if( size <= 0 )
    {
        fclose(in);
        return 0;
    }
    data = malloc((size_t)size);
    assert(data);
    if( fread(data, 1, (size_t)size, in) != (size_t)size )
    {
        free(data);
        fclose(in);
        return 0;
    }
    fclose(in);
    *out = data;
    *out_size = (uint32_t)size;
    return 1;
}

/* `<stem>.memberpack`'s member ids, as the raw imports read them. */
static int*
rv_member_ids(
    const char* stem,
    int* out_count)
{
    struct LC_Pack members;
    int* ids = NULL;
    int count = 0;

    cp_member_pack_load(&members, stem, "memberpack", "record");
    if( members.max > 0 )
    {
        ids = malloc((size_t)members.count * sizeof(int));
        assert(ids);
        LC_PACK_FOR_EACH(&members, m)
            if( lc_pack_name(&members, m) )
                ids[count++] = m;
    }
    lc_pack_free(&members);
    *out_count = count;
    return ids;
}

static uint8_t*
rv_encode(
    const uint8_t* payload,
    uint32_t payload_size,
    uint32_t* key,
    uint32_t* out_size)
{
    uint32_t bound = RSCache_ArchiveEncodeBound(payload_size, RSCACHE_ARCHIVE_COMPRESSION_GZIP);
    uint8_t* container = malloc(bound ? bound : 1);

    assert(container);
    *out_size = RSCache_ArchiveEncode(container, bound, payload, payload_size,
                                      RSCACHE_ARCHIVE_COMPRESSION_GZIP, key);
    if( *out_size == 0 )
    {
        free(container);
        return NULL;
    }
    return container;
}

static int
rv_slot(
    const struct rv_build* b,
    const struct RSCache_PackRevGroup* group)
{
    return (int)(group - b->index->groups);
}

/* A raw group (stored bytes from the tree): written whole, synced as today. */
static int
rv_raw_group(
    struct rv_build* b,
    const struct RSCache_PackRevGroup* group,
    const char* dir,
    int* dirty)
{
    struct rv_group* g = &b->groups[rv_slot(b, group)];
    char path[1600];
    char stem[1600];
    int* ids;
    int count = 0;

    /* A config group's bytes sit with the revision's records (cp_tree_dir). */
    if( strcmp(dir, "configs") == 0 )
    {
        char cfg_dir[1100];

        cp_tree_dir(cfg_dir, sizeof(cfg_dir), b->ctx->srcdir, "configs");
        snprintf(stem, sizeof(stem), "%s/%s", cfg_dir, group->file ? group->file : group->name);
    }
    else
        snprintf(stem, sizeof(stem), "%s/%s/%s", b->ctx->srcdir, dir,
                 group->file ? group->file : group->name);
    snprintf(path, sizeof(path), "%s.bin", stem);
    if( !rv_read_file(path, &g->whole, &g->whole_size) )
        return rv_fail(&b->pending, group->pack, group->line, "%s: no %s/%s.bin to carry",
                       group->name, dir, group->name);
    ids = rv_member_ids(stem, &count);
    if( !cp_reference_sync(b->ctx, b->table_id, (int)group->id, g->whole, (int)g->whole_size,
                           ids, count, dirty) )
    {
        free(ids);
        return rv_fail(&b->pending, group->pack, group->line, "%s: the reference entry did not "
                                                              "update", group->name);
    }
    free(ids);
    g->ready = 1;
    b->groups_whole++;
    return 1;
}

static int
rv_id_cmp(
    const void* a,
    const void* b)
{
    uint32_t x = *(const uint32_t*)a;
    uint32_t y = *(const uint32_t*)b;

    return x < y ? -1 : (x > y ? 1 : 0);
}

struct rv_candidate
{
    uint32_t id;
    int rank;
    const uint8_t* data;
    uint32_t size;
};

static int
rv_candidate_cmp(
    const void* a,
    const void* b)
{
    const struct rv_candidate* x = a;
    const struct rv_candidate* y = b;

    if( x->id != y->id )
        return x->id < y->id ? -1 : 1;
    return x->rank < y->rank ? -1 : (x->rank > y->rank ? 1 : 0);
}

/*
 * A base-cache record that survives into a WIDE type's group is in the base's
 * (Jagex) layout: decode it with the plain profile and, when it holds a field
 * the wide form widens, write it again with the wide one (docs/
 * PACK_REVCONFIG.md, "Wide ids on the client"). Every other record's bytes
 * are the same in both layouts and are kept. New bytes are `*owned`, for the
 * caller to free once copied.
 */
static int
rv_widen_base(
    struct rv_build* b,
    const struct RSCache_PackRevGroup* group,
    enum CP_TypeId type,
    struct rv_candidate* record,
    uint8_t** owned)
{
    struct CP_Ctx* ctx = b->ctx;
    uint8_t* out = NULL;
    uint32_t written = 0;
    int widen = 0;

    if( type == CP_TYPE_LOC && (g_rv.wide & RSCACHE_WIDE_LOC) )
    {
        struct RSCache_Dat2ConfigLoc* loc =
            RSCache_Dat2ConfigLocNewDecodeProfile(&g_rv.plain, (char*)record->data, (int)record->size);
        assert(loc);
        widen = RSCache_PresenceHas(&loc->present, RSCACHE_LOC_FIELD_MULTI) ||
                RSCache_PresenceHas(&loc->present, RSCACHE_LOC_FIELD_MULTI_DEFAULT);
        if( widen )
        {
            uint32_t cap = RSCache_Dat2ConfigLocEncodeBound(loc);
            out = malloc(cap);
            assert(out);
            written = RSCache_Dat2ConfigLocEncode(&ctx->profile, loc, out, cap);
        }
        RSCache_Dat2ConfigLocFree(loc);
    }
    else if( type == CP_TYPE_NPC && (g_rv.wide & RSCACHE_WIDE_NPC) )
    {
        struct RSCache_Dat2ConfigNpc* npc =
            RSCache_Dat2ConfigNpcNewDecodeProfile(&g_rv.plain, (char*)record->data, (int)record->size);
        assert(npc);
        widen = RSCache_PresenceHas(&npc->present, RSCACHE_NPC_FIELD_MULTI);
        if( widen )
        {
            uint32_t cap = RSCache_Dat2ConfigNpcEncodeBound(npc);
            out = malloc(cap);
            assert(out);
            written = RSCache_Dat2ConfigNpcEncodeProfile(&ctx->profile, npc, out, cap);
        }
        RSCache_Dat2ConfigNpcFree(npc);
    }
    else if( type == CP_TYPE_OBJ && (g_rv.wide & RSCACHE_WIDE_OBJ) )
    {
        static const int k_fields[] = {
            RSCACHE_OBJ_FIELD_CERTLINK,        RSCACHE_OBJ_FIELD_CERTTEMPLATE,
            RSCACHE_OBJ_FIELD_BOUGHTLINK,      RSCACHE_OBJ_FIELD_BOUGHTTEMPLATE,
            RSCACHE_OBJ_FIELD_PLACEHOLDERLINK, RSCACHE_OBJ_FIELD_PLACEHOLDERTEMPLATE,
            RSCACHE_OBJ_FIELD_COUNTOBJ1,       RSCACHE_OBJ_FIELD_COUNTOBJ2,
            RSCACHE_OBJ_FIELD_COUNTOBJ3,       RSCACHE_OBJ_FIELD_COUNTOBJ4,
            RSCACHE_OBJ_FIELD_COUNTOBJ5,       RSCACHE_OBJ_FIELD_COUNTOBJ6,
            RSCACHE_OBJ_FIELD_COUNTOBJ7,       RSCACHE_OBJ_FIELD_COUNTOBJ8,
            RSCACHE_OBJ_FIELD_COUNTOBJ9,       RSCACHE_OBJ_FIELD_COUNTOBJ10,
        };
        struct RSCache_Dat2ConfigObj* obj =
            RSCache_Dat2ConfigObjNewDecodeProfile(&g_rv.plain, (char*)record->data, (int)record->size);
        assert(obj);
        for( size_t f = 0; f < sizeof(k_fields) / sizeof(k_fields[0]); f++ )
            widen |= RSCache_PresenceHas(&obj->present, k_fields[f]);
        if( widen )
        {
            uint32_t cap = RSCache_Dat2ConfigObjEncodeBound(obj);
            out = malloc(cap);
            assert(out);
            written = RSCache_Dat2ConfigObjEncodeProfile(&ctx->profile, obj, out, cap);
        }
        RSCache_Dat2ConfigObjFree(obj);
    }
    if( !widen )
        return 1;
    if( written == 0 )
    {
        free(out);
        return rv_fail(&b->pending, group->pack, group->line,
                       "%s %u: the base cache's record does not re-encode wide",
                       group->type->name, record->id);
    }
    *owned = out;
    record->data = out;
    record->size = written;
    return 1;
}

/*
 * ctx->client_roots for one type (pack_type reads them; the server's gathering
 * after the client output reads the last type's, so a following build that
 * takes that type sets them all the same).
 */
static int
rv_client_roots(
    struct rv_build* b,
    const struct RSCache_PackRevGroup* group)
{
    struct CP_Ctx* ctx = b->ctx;
    const struct RSCache_PackRevType* type = group->type;

    /* The type's client tables beyond the export's: each one's folder holds
     * the bodies of the records it names (configs/torirs/<type>.names beside
     * configs/torirs/*.<type>). */
    ctx->client_root_count = 0;
    for( int i = 0; i < type->table_count; i++ )
    {
        const struct RSCache_PackRevTable* table = &type->tables[i];
        const char* slash = strrchr(table->path, '/');
        char dir[1024];
        int dup = 0;

        if( !(table->outputs & (1u << b->output)) || !slash )
            continue;
        snprintf(dir, sizeof(dir), "%.*s", (int)(slash - table->path), table->path);
        for( int r = 0; r < ctx->client_root_count && !dup; r++ )
            dup = strcmp(ctx->client_roots[r], dir) == 0;
        if( dup )
            continue;
        if( ctx->client_root_count >= (int)(sizeof(ctx->client_roots) / sizeof(ctx->client_roots[0])) )
            return rv_fail(&b->pending, group->pack, group->line,
                           "%s: more than %d folders of client tables", type->name,
                           (int)(sizeof(ctx->client_roots) / sizeof(ctx->client_roots[0])));
        snprintf(ctx->client_roots[ctx->client_root_count++], sizeof(ctx->client_roots[0]), "%s",
                 dir);
    }
    /* A world built on another world (torirs_extras on torirs) lists both
     * world folders as [sources] configs roots but states ONE table per type,
     * its own, which restates the other's names. The other folder's records
     * are still the world's records: when this output already reads a world
     * folder's records, every `.revision` configs root holding a table of the
     * type is one too (configs/torirs/torirslive.enum in torirs_extras). */
    {
        int world_output = 0;

        for( int r = 0; r < ctx->client_root_count && !world_output; r++ )
        {
            char marker[1100];
            struct stat st;

            snprintf(marker, sizeof(marker), "%s/.revision", ctx->client_roots[r]);
            world_output = stat(marker, &st) == 0;
        }
        /* A world table that also names server-only records is split by
         * tools/pack_revconfig_init.py: its pins become the generated
         * `tables/<world>.<type>.client.names` in pack/<world>/, a folder
         * that holds no record bodies. That table is the world's client
         * table all the same (torirs_extras's varp and dbrow pins), so the
         * world folders below hold its records. */
        for( int i = 0; i < type->table_count && !world_output; i++ )
        {
            const struct RSCache_PackRevTable* table = &type->tables[i];
            const char* slash = strrchr(table->path, '/');
            size_t len = strlen(table->path);
            static const char k_split[] = ".client.names";

            if( !(table->outputs & (1u << b->output)) || !slash )
                continue;
            world_output = slash - table->path >= 6 && strncmp(slash - 6, "tables", 6) == 0 &&
                           (slash - table->path == 6 || slash[-7] == '/') &&
                           len > sizeof(k_split) - 1 &&
                           strcmp(table->path + len - (sizeof(k_split) - 1), k_split) == 0;
        }
        for( int r = 0; world_output && r < g_rv.root_count; r++ )
        {
            char dir[1100];
            char probe[1200];
            char real[PATH_MAX];
            struct stat st;
            int dup = 0;

            snprintf(dir, sizeof(dir), "%s/%s", ctx->srcdir, g_rv.roots[r]);
            snprintf(probe, sizeof(probe), "%s/.revision", dir);
            if( stat(probe, &st) != 0 )
                continue;
            snprintf(probe, sizeof(probe), "%s/%s.names", dir, type->name);
            if( stat(probe, &st) != 0 || !realpath(dir, real) )
                continue;
            for( int c = 0; c < ctx->client_root_count && !dup; c++ )
            {
                char other[PATH_MAX];

                dup = realpath(ctx->client_roots[c], other) && strcmp(other, real) == 0;
            }
            if( dup )
                continue;
            if( ctx->client_root_count >=
                (int)(sizeof(ctx->client_roots) / sizeof(ctx->client_roots[0])) )
                return rv_fail(&b->pending, group->pack, group->line,
                               "%s: more than %d folders of world records", type->name,
                               (int)(sizeof(ctx->client_roots) / sizeof(ctx->client_roots[0])));
            snprintf(ctx->client_roots[ctx->client_root_count++], sizeof(ctx->client_roots[0]),
                     "%s", real);
        }
    }
    return 1;
}

/*
 * One config type: what RSCache_Dat2EditCommit writes for it in today's pack.
 * The records `cp_client_pack_type` stages, over the base group's records;
 * untouched when it stages none. The layout's record set for this output is
 * checked against it.
 */
static int
rv_config_type(
    struct rv_build* b,
    const struct RSCache_PackRevGroup* group,
    struct RSCache_Dat2Edit* edit,
    int* any_put)
{
    struct CP_Ctx* ctx = b->ctx;
    const struct RSCache_PackRevType* type = group->type;
    struct rv_group* g = &b->groups[rv_slot(b, group)];
    int t = cp_type_by_name(type->name);
    int records = 0;
    int failed = 0;
    int puts;
    int ok;
    struct CP_Group base;
    int have_base;
    int capacity;
    int delta;
    struct RSCache_FileList* previous = NULL;
    const struct CP_Unit* previous_unit = NULL;

    if( t < 0 )
        return rv_fail(&b->pending, group->pack, group->line, "%s is not a config type cachepack "
                                                              "encodes", type->name);
    if( cp_type(t)->config_kind != (int)group->id )
        return rv_fail(&b->pending, group->pack, group->line,
                       "%s is config group %d in this cachepack, not %u", type->name,
                       cp_type(t)->config_kind, group->id);

    if( !rv_client_roots(b, group) )
        return 0;
    /* A kept stand-in's group of this type is the last build's: absent from
     * its table, the puts below make it afresh (a record removed since is
     * not merged back in). */
    if( ctx->stand_in_configs && RSCache_ReferenceTableHasArchive(b->table, (int)group->id) )
        RSCache_ReferenceTableSetHasArchive(b->table, (int)group->id, false);
    cp_client_capture_begin();
    ok = cp_client_pack_type(ctx, (enum CP_TypeId)t, edit, b->table_id, &records, &failed);
    puts = cp_client_capture_end();
    if( !ok || failed )
        return rv_fail(&b->pending, group->pack, group->line,
                       "%s: %d record(s) failed to encode (see above)", type->name, failed);
    /* Only the records that moved were packed (cp_records.h): every other
     * record's file is the previous build's, from its group. */
    delta = cp_records_was_delta(t);
    if( delta )
    {
        uint32_t size = 0;
        uint8_t* bytes;

        previous_unit = cp_prevbuild_previous_group(ctx->prevbuild, (int32_t)group->id);
        bytes = previous_unit && previous_unit->file_count > 0
                    ? cp_exact_previous_container(ctx, b->table_id, (int)group->id, &size)
                    : NULL;
        if( bytes )
        {
            uint32_t payload_size = 0;
            uint8_t* payload = cp_exact_container_payload(bytes, size, &payload_size);

            previous = payload ? RSCache_FileListNewFromDecode((char*)payload, (int)payload_size,
                                                               previous_unit->file_count)
                               : NULL;
            free(payload);
            free(bytes);
        }
        if( !previous || previous->file_count != previous_unit->file_count )
        {
            if( previous )
                RSCache_FileListFree(previous);
            return rv_fail(&b->pending, group->pack, group->line,
                           "%s: the previous build's group does not read back", type->name);
        }
    }

    /* A wide type's group is rewritten file by file even with nothing put:
     * its base records may need the wide layout (rv_widen_base). */
    if( puts == 0 && !delta && !((t == CP_TYPE_LOC && (g_rv.wide & RSCACHE_WIDE_LOC)) ||
                       (t == CP_TYPE_NPC && (g_rv.wide & RSCACHE_WIDE_NPC)) ||
                       (t == CP_TYPE_OBJ && (g_rv.wide & RSCACHE_WIDE_OBJ))) )
    {
        /* Dat2Edit leaves a group nothing was put into alone: the base bytes. */
        struct RSCache_Dat2DiskArchive* raw =
            RSCache_Dat2DiskArchiveNewLoadRaw(ctx->cache.disk, b->table_id, (int)group->id);

        if( !raw )
            return rv_fail(&b->pending, group->pack, group->line,
                           "%s: nothing encodes it and the base cache has no group %u",
                           type->name, group->id);
        g->whole = malloc((size_t)raw->data_size);
        assert(g->whole);
        memcpy(g->whole, raw->data, (size_t)raw->data_size);
        g->whole_size = (uint32_t)raw->data_size;
        RSCache_Dat2DiskArchiveFree(raw);
        g->ready = 1;
        b->groups_whole++;
        return 1;
    }
    *any_put = 1;

    memset(&base, 0, sizeof(base));
    have_base = cp_group_open(ctx, (enum CP_TypeId)t, &base);
    capacity = puts + (have_base ? base.count : 0) + (previous ? previous->file_count : 0);

    /*
     * Every candidate as (id, rank): the base group's records rank 0, the puts
     * 1 + their order, so after a sort the last entry of each id is the one
     * Dat2Edit keeps (a put replaces the base record and a later put an
     * earlier one).
     */
    {
        struct rv_candidate* all = malloc((size_t)capacity * sizeof(*all));
        int n = 0;

        assert(all);
        for( int i = 0; have_base && i < base.count; i++ )
        {
            int size = 0;

            all[n].id = (uint32_t)(base.ids ? base.ids[i] : i);
            all[n].rank = 0;
            all[n].data = cp_group_record(&base, i, &size);
            all[n].size = (uint32_t)(size > 0 ? size : 0);
            n++;
        }
        /* The previous build's files of the records not packed again, as
         * written (a wide one is already wide: rank 0 alone is widened). A
         * planned record's old file goes: it is put again, or it is gone. */
        for( int i = 0; previous && i < previous->file_count; i++ )
        {
            int id = previous_unit->file_ids[i];

            if( cp_records_planned_id(t, id) )
                continue;
            all[n].id = (uint32_t)id;
            all[n].rank = 1;
            all[n].data = (const uint8_t*)previous->files[i];
            all[n].size = (uint32_t)previous->file_sizes[i];
            n++;
        }
        for( int i = 0; i < puts; i++ )
        {
            int archive;
            int file;

            cp_client_captured(i, &archive, &file, &all[n].data, &all[n].size);
            if( archive != (int)group->id )
            {
                free(all);
                if( have_base )
                    cp_group_free(&base);
                return rv_fail(&b->pending, group->pack, group->line,
                               "%s put a record into config group %d", type->name, archive);
            }
            all[n].id = (uint32_t)file;
            all[n].rank = 2 + i;
            n++;
        }
        qsort(all, (size_t)n, sizeof(*all), rv_candidate_cmp);

        g->file_ids = malloc((size_t)(n + 1) * sizeof(*g->file_ids));
        g->file_data = calloc((size_t)(n + 1), sizeof(*g->file_data));
        g->file_sizes = malloc((size_t)(n + 1) * sizeof(*g->file_sizes));
        assert(g->file_ids);
        assert(g->file_data);
        assert(g->file_sizes);
        for( int i = 0; i < n; i++ )
        {
            if( i + 1 < n && all[i + 1].id == all[i].id )
                continue;
            uint8_t* widened = NULL;

            if( all[i].rank == 0 && g_rv.wide &&
                !rv_widen_base(b, group, (enum CP_TypeId)t, &all[i], &widened) )
            {
                free(all);
                if( have_base )
                    cp_group_free(&base);
                return 0;
            }
            g->file_ids[g->file_count] = all[i].id;
            g->file_data[g->file_count] = malloc(all[i].size ? all[i].size : 1);
            assert(g->file_data[g->file_count]);
            if( all[i].size )
                memcpy(g->file_data[g->file_count], all[i].data, all[i].size);
            free(widened);
            g->file_sizes[g->file_count] = all[i].size;
            g->file_count++;
        }
        free(all);
    }
    if( have_base )
        cp_group_free(&base);
    if( previous )
        RSCache_FileListFree(previous);
    /* On the empty stand-in the records also go into it (committed after
     * every type, rv_prepare_configs): the scripts compile later against what
     * the cache holds -- param types, dbtable columns -- and a base would have
     * held them. */
    if( ctx->rev_empty_base[0] )
    {
        for( int i = 0; i < g->file_count; i++ )
        {
            bool put = RSCache_Dat2EditPutFile(edit, b->table_id, (int)group->id,
                                               (int)g->file_ids[i], g->file_data[i],
                                               g->file_sizes[i]);
            assert(put);
            (void)put;
        }
    }

    /* The layout's records for this output against what was written. */
    {
        int unlisted = 0;

        for( int i = 0; i < g->file_count; i++ )
        {
            const struct RSCache_PackRevRecord* record =
                RSCache_PackRevRecordFind(type, g->file_ids[i]);

            if( !record || !(record->outputs & b->bit) )
            {
                if( unlisted++ < 5 )
                    fprintf(stderr, "cachepack: %s record %u is in the group, but %s does not "
                                    "list it for %s\n",
                            type->name, g->file_ids[i], record ? record->name : "the layout",
                            b->config->outputs[b->output].name);
            }
        }
        if( unlisted )
            return rv_fail(&b->pending, group->pack, group->line,
                           "%s: %d record(s) in the group the layout does not list",
                           type->name, unlisted);
        for( int i = 0; i < type->record_count; i++ )
        {
            const struct RSCache_PackRevRecord* record = &type->records[i];
            uint32_t id = record->id;

            if( !(record->outputs & b->bit) )
                continue;
            if( !bsearch(&id, g->file_ids, (size_t)g->file_count, sizeof(id), rv_id_cmp) )
            {
                if( b->listed_absent++ < 20 )
                    printf("  note: %s %s (%u) is listed for %s but has no record\n", type->name,
                           record->name, id, b->config->outputs[b->output].name);
            }
        }
    }

    {
        int base_version = RSCache_ReferenceTableHasArchive(b->table, (int)group->id)
                               ? RSCache_ReferenceTableVersion(b->table, (int)group->id)
                               : 0;

        g->has_version = 1;
        g->version = (uint32_t)(base_version <= 0 ? 1 : base_version + 1);
    }
    g->ready = 1;
    b->groups_files++;
    return 1;
}

static uint64_t rv_group_line_hash(const struct RSCache_PackRevGroup* group);

/*
 * A following build's config type taken from the previous build: its group's
 * container from the previous client output, its records put into the
 * stand-in from those bytes (the scripts compile against what it holds, as
 * after a fresh pack), its client-key entries and counters replayed. NULL
 * when it is not taken (nothing changed yet: the caller packs it).
 */
static const struct CP_Unit*
rv_take_type(
    struct rv_build* b,
    const struct RSCache_PackRevGroup* group,
    struct RSCache_Dat2Edit* edit,
    uint8_t** out_bytes,
    uint32_t* out_size)
{
    struct CP_Ctx* ctx = b->ctx;
    struct rv_group* g = &b->groups[rv_slot(b, group)];
    const struct CP_Unit* u = cp_prevbuild_previous_group(ctx->prevbuild, (int32_t)group->id);
    struct RSCache_FileList* files = NULL;
    uint8_t* bytes;
    uint32_t size = 0;

    if( !u || u->file_count <= 0 || !u->file_ids ||
        !cp_prevbuild_line_same(u, rv_group_line_hash(group)) ||
        !cp_type_unit_records_same(u, group->type, b->bit) || !cp_read_set_same(&u->reads) )
        return NULL;
    /* The stand-in holds its records and the previous generation its group:
     * inherited, nothing read (*out_bytes NULL). */
    if( ctx->stand_in_configs && rv_inheritable(b, (int)group->id) )
    {
        g->file_ids = malloc(((size_t)u->file_count + 1) * sizeof(*g->file_ids));
        assert(g->file_ids);
        for( int k = 0; k < u->file_count; k++ )
            g->file_ids[k] = (uint32_t)u->file_ids[k];
        g->file_count = u->file_count;
        cp_type_unit_replay(ctx, u);
        *out_bytes = NULL;
        *out_size = 0;
        return u;
    }
    bytes = cp_exact_previous_container(ctx, b->table_id, (int)group->id, &size);
    if( !bytes )
        return NULL;
    /* A stand-in kept from the last build holds this type's records already
     * (they did not move since). */
    if( ctx->rev_empty_base[0] && !ctx->stand_in_configs )
    {
        uint32_t payload_size = 0;
        uint8_t* payload = cp_exact_container_payload(bytes, size, &payload_size);

        files = payload ? RSCache_FileListNewFromDecode((char*)payload, (int)payload_size,
                                                        u->file_count)
                        : NULL;
        free(payload);
        if( !files || files->file_count != u->file_count )
        {
            if( files )
                RSCache_FileListFree(files);
            free(bytes);
            return NULL;
        }
        for( int k = 0; k < files->file_count; k++ )
        {
            bool put = RSCache_Dat2EditPutFile(edit, b->table_id, (int)group->id, u->file_ids[k],
                                               (const uint8_t*)files->files[k],
                                               (size_t)files->file_sizes[k]);

            assert(put);
            (void)put;
        }
        RSCache_FileListFree(files);
    }
    g->file_ids = malloc(((size_t)u->file_count + 1) * sizeof(*g->file_ids));
    assert(g->file_ids);
    for( int k = 0; k < u->file_count; k++ )
        g->file_ids[k] = (uint32_t)u->file_ids[k];
    g->file_count = u->file_count;
    cp_type_unit_replay(ctx, u);
    *out_bytes = bytes;
    *out_size = size;
    return u;
}

/*
 * Index 2: the types first (today's config commit), then the raw groups.
 *
 * A following build whose configs index moved (a record edited, Copy to new)
 * takes each type whose own reads, walk, lookups and layout records are the
 * same from the previous build (rv_take_type, cp_incremental.h's
 * CP_TypeRecord), when the index's other reads are (its name tables and the
 * listings of its record folders aside: what a type used of those is in its
 * own unit); the others are packed and recorded. The fresh pack's order is
 * kept: every type's records into the stand-in, its commit, the raw groups'
 * syncs (the passes), and only then the taken groups' syncs, which move no
 * pass.
 */
static int
rv_prepare_configs(struct rv_build* b)
{
    struct CP_Ctx* ctx = b->ctx;
    struct CP_PrevBuild* pb = ctx->prevbuild;
    struct RSCache_Dat2Edit* edit = RSCache_Dat2EditNew(ctx->cache.disk);
    int n = b->index->group_count;

    /* The service's stand-in is read back by this process alone. */
    if( ctx->resident )
        RSCache_Dat2EditSetCompression(edit, RSCACHE_ARCHIVE_COMPRESSION_NONE);
    const struct CP_Unit** taken = calloc((size_t)n + 1, sizeof(*taken));
    uint8_t** bytes = calloc((size_t)n + 1, sizeof(*bytes));
    uint32_t* sizes = calloc((size_t)n + 1, sizeof(*sizes));
    int per_type = pb && pb->tracking && !ctx->client_keys_write[0];
    int common = per_type && cp_prevbuild_index_common_same(pb);
    int any_put = 0;
    int dirty = 0;
    int ok = 1;
    int types_taken = 0;
    int types_packed = 0;
    int types_delta = 0;

    assert(edit);
    assert(taken);
    assert(bytes);
    assert(sizes);
    if( !b->table )
    {
        RSCache_Dat2EditFree(edit);
        free(taken);
        free(bytes);
        free(sizes);
        return rv_fail(&b->pending, b->config->path, 0,
                       "the base cache has no config reference table");
    }
    printf("Packing configs from %s\n", ctx->srcdir);
    for( int i = 0; ok && i < n; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];
        struct rv_group* g = &b->groups[rv_slot(b, group)];
        int t;

        if( !(group->outputs & b->bit) || !group->type )
            continue;
        t = cp_type_by_name(group->type->name);
        if( common && t >= 0 )
            taken[i] = rv_take_type(b, group, edit, &bytes[i], &sizes[i]);
        if( taken[i] )
        {
            /* Its first build put records: an exact build packs no type
             * that puts none. */
            any_put = 1;
            types_taken++;
            continue;
        }
        if( per_type && t >= 0 )
        {
            struct CP_TypeRecord record;
            struct CP_ReadSet own;
            struct CP_ReadSet other;
            int* ids = NULL;

            const struct CP_Unit* previous = NULL;

            memset(&own, 0, sizeof(own));
            memset(&other, 0, sizeof(other));
            /* Its unit the same but for its own record files and names: only
             * the records that moved are packed (cp_records.h). */
            if( common )
            {
                previous = cp_prevbuild_previous_group(pb, (int32_t)group->id);
                if( previous && (previous->file_count <= 0 || !previous->file_ids ||
                                 !cp_prevbuild_line_same(previous, rv_group_line_hash(group))) )
                    previous = NULL;
            }
            cp_records_want(ctx, t, previous);
            cp_type_record_begin(&record, ctx, t, group->type, b->bit);
            ok = rv_config_type(b, group, edit, &any_put);
            cp_type_record_end(&record, 0, &own, &other);
            /* The other records' lookups and tables, which this pack did not
             * ask again, stay the unit's; and what the index read for them. */
            if( ok && cp_records_was_delta(t) )
            {
                cp_records_carry_reads(previous, &own);
                types_delta++;
            }
            cp_prevbuild_index_add(pb, &other);
            if( ok && g->file_ids )
            {
                ids = malloc(((size_t)g->file_count + 1) * sizeof(*ids));
                assert(ids);
                for( int k = 0; k < g->file_count; k++ )
                    ids[k] = (int)g->file_ids[k];
                cp_prevbuild_note_line(pb, (int32_t)group->id, rv_group_line_hash(group));
                cp_prevbuild_group_built_own(pb, (int32_t)group->id, &own, ids, g->file_count);
            }
            free(ids);
            cp_read_set_free(&own);
            cp_read_set_free(&other);
        }
        else
            ok = rv_config_type(b, group, edit, &any_put);
        types_packed++;
    }
    /* The roots the last type leaves are the ones the server's gathering
     * reads: set them for a taken last type as its pack would have. */
    for( int i = n - 1; ok && i >= 0; i-- )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];

        if( !(group->outputs & b->bit) || !group->type )
            continue;
        if( taken[i] )
            ok = rv_client_roots(b, group);
        break;
    }
    if( ok && ctx->rev_empty_base[0] && !RSCache_Dat2EditCommit(edit, g_rv.base) )
        ok = rv_fail(&b->pending, g_rv.base, 0, "the config records did not write into the "
                                                "empty stand-in cache");
    RSCache_Dat2EditFree(edit);
    if( any_put )
        b->passes++;
    for( int i = 0; ok && i < n; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];

        if( (group->outputs & b->bit) && !group->type )
            ok = rv_raw_group(b, group, "configs", &dirty);
    }
    if( dirty )
        b->passes++;
    for( int i = 0; ok && i < n; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];
        struct rv_group* g = &b->groups[rv_slot(b, group)];
        int moved = 0;

        if( !taken[i] )
            continue;
        if( !bytes[i] )
        {
            /* Inherited (rv_take_type). */
            g->inherit = 1;
            g->ready = 1;
            b->groups_whole++;
            b->groups_inherited++;
            cp_prevbuild_note_line(pb, (int32_t)group->id, rv_group_line_hash(group));
            cp_prevbuild_group_reused(pb, taken[i]);
            continue;
        }
        g->whole = bytes[i];
        g->whole_size = sizes[i];
        bytes[i] = NULL;
        if( !cp_reference_sync(ctx, b->table_id, (int)group->id, g->whole, (int)g->whole_size,
                               taken[i]->file_ids, taken[i]->file_count, &moved) )
        {
            ok = rv_fail(&b->pending, group->pack, group->line,
                         "%s: the reference entry did not update", group->name);
            break;
        }
        g->ready = 1;
        b->groups_whole++;
        cp_exact_passthrough(b->table_id, (int)group->id);
        cp_prevbuild_note_line(pb, (int32_t)group->id, rv_group_line_hash(group));
        cp_prevbuild_group_reused(pb, taken[i]);
    }
    /* A type packed record by record read on first use only what its
     * records needed: what the index read for the others the last time stays
     * the index's (those reads are still the same: the index's are). */
    if( ok && types_delta )
    {
        const struct CP_Unit* before =
            cp_prevbuild_previous_unit(pb, CP_UNIT_INDEX, pb->index_table, 0);
        struct CP_ReadSet same;

        memset(&same, 0, sizeof(same));
        for( int r = 0; before && r < before->reads.count; r++ )
        {
            if( cp_read_same(&before->reads.reads[r]) )
                cp_read_set_add(&same, &before->reads.reads[r]);
        }
        cp_prevbuild_index_add(pb, &same);
        cp_read_set_free(&same);
    }
    for( int i = 0; i < n; i++ )
        free(bytes[i]);
    free(bytes);
    free(sizes);
    free(taken);
    b->types_recorded = per_type;
    if( per_type && types_taken )
        printf("  index %-3u %6d config type(s) taken from the previous build, %d packed\n",
               b->index->id, types_taken, types_packed);
    return ok;
}

/* What a group's statement line says, not where it stands (cp_prevbuild_note_line). */
static uint64_t
rv_fnv(
    uint64_t hash,
    const void* data,
    size_t size)
{
    const uint8_t* bytes = data;

    for( size_t i = 0; i < size; i++ )
    {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

static uint64_t
rv_fnv_str(
    uint64_t hash,
    const char* text)
{
    return text ? rv_fnv(hash, text, strlen(text) + 1) : rv_fnv(hash, "\xff", 1);
}

static uint64_t
rv_group_line_hash(const struct RSCache_PackRevGroup* group)
{
    uint64_t hash = 1469598103934665603ull;
    int32_t numbers[6] = { (int32_t)group->hash, group->hashcode, (int32_t)group->id,
                           group->pinned, group->id_class, (int32_t)group->outputs };

    hash = rv_fnv_str(hash, group->name);
    hash = rv_fnv_str(hash, group->file);
    hash = rv_fnv_str(hash, group->hashname);
    hash = rv_fnv(hash, numbers, sizeof(numbers));
    if( group->type )
    {
        hash = rv_fnv_str(hash, group->type->name);
        for( int t = 0; t < group->type->table_count; t++ )
        {
            const struct RSCache_PackRevTable* table = &group->type->tables[t];

            hash = rv_fnv_str(hash, table->path);
            hash = rv_fnv(hash, &table->outputs, sizeof(table->outputs));
            for( int e = 0; e < table->except_count; e++ )
                hash = rv_fnv_str(hash, table->excepts[e]);
        }
    }
    return hash;
}

/* What an index's statements say beside its groups' lines (cp_prevbuild_note_index). */
static uint64_t
rv_index_hash(const struct RSCache_PackRevIndex* index)
{
    uint64_t hash = 1469598103934665603ull;

    hash = rv_fnv(hash, &index->id, sizeof(index->id));
    hash = rv_fnv(hash, &index->outputs, sizeof(index->outputs));
    for( int p = 0; p < index->pack_count; p++ )
    {
        hash = rv_fnv_str(hash, index->packs[p].path);
        hash = rv_fnv(hash, &index->packs[p].output, sizeof(index->packs[p].output));
    }
    for( int c = 0; c < index->class_count; c++ )
        hash = rv_fnv_str(hash, index->class_labels[c]);
    for( int r = 0; r < index->retired_count; r++ )
    {
        hash = rv_fnv_str(hash, index->retired[r].name);
        hash = rv_fnv(hash, &index->retired[r].id, sizeof(index->retired[r].id));
        hash = rv_fnv_str(hash, index->retired[r].id_class);
    }
    return hash;
}

/* Not a group: the unit that records the configs index's passes. */
#define RV_PASSES_UNIT INT32_MAX

/*
 * Everything the client scripts' compile can ask of the configs in the
 * stand-in (cp_decode.c, cs2_state_ready): the names of the types it names
 * records by (cs2_seed_record_names), the params' groups (their value types)
 * and the dbtables' (their columns), as they stand now. A record edit that
 * moves none of it leaves every script's compile as it was
 * (cp_prevbuild_stand_in_env).
 */
static uint64_t
rv_stand_in_env(
    struct rv_build* b,
    int configs,
    uint64_t* out_names)
{
    static const enum CP_TypeId k_named[] = {
        CP_TYPE_INV, CP_TYPE_LOC,    CP_TYPE_NPC,    CP_TYPE_OBJ,  CP_TYPE_PARAM,
        CP_TYPE_SEQ, CP_TYPE_STRUCT, CP_TYPE_VARBIT, CP_TYPE_VARP, CP_TYPE_VARC,
    };
    static const enum CP_TypeId k_read[] = { CP_TYPE_PARAM, CP_TYPE_DBTABLE };
    struct CP_Ctx* ctx = b->ctx;
    uint64_t env = 1469598103934665603ull;
    uint64_t names = 1469598103934665603ull;

    for( size_t i = 0; i < sizeof(k_named) / sizeof(k_named[0]); i++ )
    {
        uint64_t h = cp_names_pack_hash(&ctx->names.packs[k_named[i]]);

        names = rv_fnv(names, &h, sizeof(h));
    }
    *out_names = names;
    for( size_t i = 0; i < sizeof(k_read) / sizeof(k_read[0]); i++ )
    {
        struct RSCache_Dat2DiskArchive* raw =
            configs == RSCACHE_DAT2_DISK_TABLE_ABSENT
                ? NULL
                : RSCache_Dat2DiskArchiveNewLoadRaw(ctx->cache.disk, configs,
                                                    cp_type(k_read[i])->config_kind);
        uint32_t size = raw ? (uint32_t)raw->data_size : 0xffffffffu;

        env = rv_fnv(env, &size, sizeof(size));
        if( raw )
        {
            env = rv_fnv(env, raw->data, (size_t)raw->data_size);
            RSCache_Dat2DiskArchiveFree(raw);
        }
    }
    return env;
}

/* After a configs index built fresh: each group's file ids (a record type's
 * records, a raw group's members), so a following build can take the index
 * whole (rv_reuse_configs). */
static void
rv_note_config_groups(struct rv_build* b)
{
    struct CP_ReadSet none;

    memset(&none, 0, sizeof(none));
    for( int i = 0; i < b->index->group_count; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];
        struct rv_group* g = &b->groups[rv_slot(b, group)];
        int* ids;
        int count = 0;

        if( !(group->outputs & b->bit) || !g->ready )
            continue;
        /* A type's unit is made as it is packed or taken (rv_prepare_configs). */
        if( group->type && b->types_recorded )
            continue;
        if( g->file_ids )
        {
            ids = malloc(((size_t)g->file_count + 1) * sizeof(*ids));
            assert(ids);
            for( int k = 0; k < g->file_count; k++ )
                ids[count++] = (int)g->file_ids[k];
        }
        else
        {
            int n = RSCache_ReferenceTableChildCount(b->table, (int)group->id);

            ids = malloc(((size_t)(n > 0 ? n : 0) + 1) * sizeof(*ids));
            assert(ids);
            for( int k = 0; k < n; k++ )
                ids[count++] = RSCache_ReferenceTableChildId(b->table, (int)group->id, k);
        }
        cp_prevbuild_note_line(b->ctx->prevbuild, (int32_t)group->id, rv_group_line_hash(group));
        cp_prevbuild_group_built(b->ctx->prevbuild, (int32_t)group->id, "", &none, ids, count);
        free(ids);
    }
    /* The passes the configs took (the table version's offset from the base):
     * a following build that takes the index whole states the same. */
    {
        int passes = b->passes;

        cp_prevbuild_group_built(b->ctx->prevbuild, RV_PASSES_UNIT, "", &none, &passes, 1);
    }
}

/*
 * The configs index taken whole from the previous build, when nothing it read
 * (and nothing before it) moved: every group's container from the previous
 * client cache, with the file ids that build recorded. The records still go
 * into the exact build's stand-in cache, as rv_config_type puts them: the
 * scripts compile against what it holds. 1 taken; -1 not taken, with
 * nothing changed (the caller packs the configs); 0 failed part way (a
 * previous build that does not hold what its memo says: the build fails).
 */
static int
rv_reuse_configs(struct rv_build* b)
{
    struct CP_Ctx* ctx = b->ctx;
    int n = b->index->group_count;
    uint8_t** bytes = calloc((size_t)n + 1, sizeof(*bytes));
    uint32_t* sizes = calloc((size_t)n + 1, sizeof(*sizes));
    const struct CP_Unit** units = calloc((size_t)n + 1, sizeof(*units));
    struct RSCache_Dat2Edit* edit = NULL;
    const struct CP_Unit* passes = NULL;
    int dirty = 0;
    int ok = 1;
    int taken;

    assert(bytes);
    assert(sizes);
    assert(units);
    assert(ctx->prevbuild);
    if( !cp_prevbuild_index_reusable(ctx->prevbuild) || !b->table ||
        ctx->client_keys_write[0] )
        ok = 0;
    for( int i = 0; ok && i < n; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];

        if( !(group->outputs & b->bit) )
            continue;
        units[i] = cp_prevbuild_previous_group(ctx->prevbuild, (int32_t)group->id);
        /* Each group's statement line as the previous build recorded it, and
         * a type's own reads (its record files, its walk, its lookups: in
         * its unit since the types are reused one by one). */
        if( units[i] && !cp_prevbuild_line_same(units[i], rv_group_line_hash(group)) )
            units[i] = NULL;
        if( units[i] && group->type &&
            (!cp_type_unit_records_same(units[i], group->type, b->bit) ||
             !cp_read_set_same(&units[i]->reads)) )
            units[i] = NULL;
        bytes[i] = units[i] ? cp_exact_previous_container(ctx, b->table_id, (int)group->id,
                                                          &sizes[i])
                            : NULL;
        ok = bytes[i] != NULL;
    }
    /* The table version: the base's plus the passes the configs took (the
     * records' commit, the raw groups'), as the previous build's index 255
     * entry states it. */
    if( ok )
    {
        passes = cp_prevbuild_previous_group(ctx->prevbuild, RV_PASSES_UNIT);
        ok = passes && passes->file_count == 1 && passes->file_ids[0] >= 0 &&
             passes->file_ids[0] <= 2;
    }
    /* Nothing above changed a thing; from here on a failure fails the build. */
    taken = ok;
    if( !taken && getenv("TORIRSPACK_REUSE_WHY") )
        fprintf(stderr, "torirspack: reuse: configs index packed (reads same %d, keys %d, "
                        "passes recorded %d)\n",
                cp_prevbuild_index_reusable(ctx->prevbuild), ctx->client_keys_write[0] != 0,
                passes != NULL);
    if( taken )
    {
        b->passes = passes->file_ids[0];
        cp_prevbuild_group_reused(ctx->prevbuild, passes);
    }
    /* A kept stand-in holds every type's records already. */
    if( ok && ctx->rev_empty_base[0] && !ctx->stand_in_configs )
    {
        edit = RSCache_Dat2EditNew(ctx->cache.disk);
        assert(edit);
    }
    /* The stand-in gets the records first, as a fresh pack commits them before
     * its raw groups: the commit restates the type groups' entries, which the
     * syncs below then set to the containers taken. */
    for( int i = 0; ok && i < n; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];
        struct rv_group* g = &b->groups[rv_slot(b, group)];
        const struct CP_Unit* u = units[i];

        if( !(group->outputs & b->bit) || !group->type )
            continue;
        g->file_ids = malloc(((size_t)u->file_count + 1) * sizeof(*g->file_ids));
        assert(g->file_ids);
        for( int k = 0; k < u->file_count; k++ )
            g->file_ids[k] = (uint32_t)u->file_ids[k];
        g->file_count = u->file_count;
        if( edit && u->file_count > 0 )
        {
            uint32_t payload_size = 0;
            uint8_t* payload = cp_exact_container_payload(bytes[i], sizes[i], &payload_size);
            struct RSCache_FileList* files =
                payload ? RSCache_FileListNewFromDecode((char*)payload, (int)payload_size,
                                                        u->file_count)
                        : NULL;

            ok = files != NULL && files->file_count == u->file_count;
            for( int k = 0; ok && k < files->file_count; k++ )
                ok = RSCache_Dat2EditPutFile(edit, b->table_id, (int)group->id, u->file_ids[k],
                                             (const uint8_t*)files->files[k],
                                             (size_t)files->file_sizes[k]);
            if( files )
                RSCache_FileListFree(files);
            free(payload);
        }
    }
    if( ok && edit && !RSCache_Dat2EditCommit(edit, g_rv.base) )
        ok = 0;
    for( int i = 0; ok && i < n; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];
        struct rv_group* g = &b->groups[rv_slot(b, group)];
        const struct CP_Unit* u = units[i];

        if( !(group->outputs & b->bit) )
            continue;
        g->whole = bytes[i];
        g->whole_size = sizes[i];
        bytes[i] = NULL;
        if( !cp_reference_sync(ctx, b->table_id, (int)group->id, g->whole, (int)g->whole_size,
                               u->file_ids, u->file_count, &dirty) )
        {
            ok = 0;
            break;
        }
        g->ready = 1;
        b->groups_whole++;
        cp_exact_passthrough(b->table_id, (int)group->id);
        cp_prevbuild_note_line(ctx->prevbuild, (int32_t)group->id, rv_group_line_hash(group));
        cp_prevbuild_group_reused(ctx->prevbuild, u);
    }
    if( edit )
        RSCache_Dat2EditFree(edit);
    for( int i = 0; i < n; i++ )
        free(bytes[i]);
    free(bytes);
    free(sizes);
    free(units);
    if( !taken )
        return -1;
    if( !ok )
        return rv_fail(&b->pending, b->config->path, 0,
                       "the previous build's configs index does not read back as its memo says");
    b->configs_reused = 1;
    /* The last type's roots, as its pack leaves them for the gathering. */
    for( int i = n - 1; i >= 0; i-- )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];

        if( !(group->outputs & b->bit) || !group->type )
            continue;
        if( !rv_client_roots(b, group) )
            return 0;
        break;
    }
    printf("  index %-3u %6d config group(s) taken from the previous build\n", b->index->id,
           b->groups_whole);
    return 1;
}

/* One whole group from a payload: encode, sync, keep the container. */
static int
rv_payload_group(
    struct rv_build* b,
    const struct RSCache_PackRevGroup* group,
    const uint8_t* payload,
    uint32_t payload_size,
    uint32_t* key,
    const int* file_ids,
    int file_count,
    int* dirty)
{
    struct rv_group* g = &b->groups[rv_slot(b, group)];

    g->whole = rv_encode(payload, payload_size, key, &g->whole_size);
    if( !g->whole )
        return rv_fail(&b->pending, group->pack, group->line, "%s did not encode", group->name);
    if( !cp_reference_sync(b->ctx, b->table_id, (int)group->id, g->whole, (int)g->whole_size,
                           file_ids, file_count, dirty) )
        return rv_fail(&b->pending, group->pack, group->line,
                       "%s: the reference entry did not update", group->name);
    g->ready = 1;
    b->groups_whole++;
    return 1;
}

static const struct RSCache_PackRevGroup*
rv_group_at(
    const struct rv_build* b,
    uint32_t id)
{
    const struct RSCache_PackRevGroup* group = RSCache_PackRevGroupFind(b->index, id);

    return group && (group->outputs & b->bit) ? group : NULL;
}

/*
 * The gameval index: flat archives from the names (types, then assets, in
 * cachepack's order), then the raw ones in id order — today's emit.
 *
 * A pure client (CP_Ctx.client_pure) packs every gameval group from the raw
 * group the tree states for it instead (`gamevals/<rev>/<name>.bin`, written by
 * tools/pack_revision_statements.py from the revision's cache and named by the pure
 * layout's 24_gamevals.pack): which ids Jagex names, and how, is the cache's
 * statement, not something the tree's names can derive. No base is read.
 */
static int
rv_prepare_gamevals(struct rv_build* b)
{
    struct CP_Ctx* ctx = b->ctx;
    int dirty = 0;
    char name[160];

    if( ctx->client_pure )
    {
        for( int i = 0; i < b->index->group_count; i++ )
        {
            const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];

            if( (group->outputs & b->bit) && !rv_raw_group(b, group, "gamevals", &dirty) )
                return 0;
        }
        if( dirty )
            b->passes++;
        return 1;
    }

    for( int pass = 0; pass < 2; pass++ )
    {
        int count = pass == 0 ? CP_TYPE_COUNT : CP_ASSET_COUNT;

        for( int k = 0; k < count; k++ )
        {
            int archive = pass == 0 ? cp_type(k)->gameval_archive : cp_asset(k)->gameval_archive;
            const char* ns = pass == 0 ? cp_type(k)->name : cp_asset(k)->pack;
            const char* filler = pass == 0 ? cp_type(k)->name : cp_asset(k)->filler;
            const struct LC_Pack* pack =
                pass == 0 ? &ctx->names.packs[k] : &ctx->names.asset_packs[k];
            const struct RSCache_PackRevGroup* group;
            uint8_t* payload = NULL;
            uint32_t payload_size = 0;
            int* ids = NULL;
            int id_count = 0;
            int ok;

            if( archive < 0 || archive == 10 || archive == 14 )
                continue;
            group = rv_group_at(b, (uint32_t)archive);
            snprintf(name, sizeof(name), "gameval_%s", ns);
            if( !group )
                continue; /* the layout leaves it out of this output */
            if( strcmp(group->name, name) != 0 )
                return rv_fail(&b->pending, group->pack, group->line,
                               "gameval group %d is %s here, but cachepack writes %s into it",
                               archive, group->name, name);
            if( !cp_gameval_payload(pack, filler, &payload, &payload_size, &ids, &id_count) )
                return rv_fail(&b->pending, group->pack, group->line,
                               "%s: the %s pack names nothing", group->name, ns);
            ok = rv_payload_group(b, group, payload, payload_size, NULL, ids, id_count, &dirty);
            free(payload);
            free(ids);
            if( !ok )
                return 0;
        }
    }
    for( int i = 0; i < b->index->group_count; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];

        if( !(group->outputs & b->bit) || b->groups[rv_slot(b, group)].ready )
            continue;
        if( !rv_raw_group(b, group, "gamevals", &dirty) )
            return 0;
    }
    if( dirty )
        b->passes++;
    return 1;
}

/* Asset groups compressed side by side (cp_parallel_for), synced in order. */
#define RV_ENCODE_BATCH 1024

struct rv_encode_job
{
    const struct RSCache_PackRevGroup* group;
    uint8_t* payload;
    uint32_t payload_size;
    int* ids;
    int id_count;
    uint32_t key[4];
    int keyed;
    uint8_t* whole;
    uint32_t whole_size;
};

struct rv_encode_pending
{
    struct rv_encode_job* jobs;
    int count;
};

static void
rv_encode_one(
    void* user,
    int i)
{
    struct rv_encode_job* job = &((struct rv_encode_pending*)user)->jobs[i];

    job->whole = rv_encode(job->payload, job->payload_size, job->keyed ? job->key : NULL,
                           &job->whole_size);
}

static void
rv_encode_drop(struct rv_encode_pending* pending)
{
    for( int i = 0; i < pending->count; i++ )
    {
        free(pending->jobs[i].payload);
        free(pending->jobs[i].ids);
        free(pending->jobs[i].whole);
    }
    pending->count = 0;
    free(pending->jobs);
    pending->jobs = NULL;
}

/* The queued groups compressed, then each synced and named in id order, as
 * the one-at-a-time loop did. */
static int
rv_encode_flush(
    struct rv_build* b,
    struct rv_encode_pending* pending,
    int* dirty)
{
    int ok = 1;

    cp_parallel_for(pending->count, rv_encode_one, pending);
    for( int i = 0; i < pending->count; i++ )
    {
        struct rv_encode_job* job = &pending->jobs[i];
        const struct RSCache_PackRevGroup* group = job->group;
        struct rv_group* g = &b->groups[rv_slot(b, group)];
        int identifier;

        if( ok && !job->whole )
            ok = rv_fail(&b->pending, group->pack, group->line, "%s did not encode", group->name);
        if( ok && !cp_reference_sync(b->ctx, b->table_id, (int)group->id, job->whole,
                                     (int)job->whole_size, job->ids, job->id_count, dirty) )
            ok = rv_fail(&b->pending, group->pack, group->line,
                         "%s: the reference entry did not update", group->name);
        if( ok )
        {
            g->whole = job->whole;
            g->whole_size = job->whole_size;
            job->whole = NULL;
            g->ready = 1;
            b->groups_whole++;
            /* The name hash its line states (hashname/hashcode), else its name's. */
            if( group->hash == RSCACHE_PACKLINE_HASH_CODE )
                identifier = (int)group->hashcode;
            else if( group->hash == RSCACHE_PACKLINE_HASH_NAME )
                identifier = RSCache_ArchiveNameHashDat2(group->hashname);
            else
                identifier = RSCache_ArchiveNameHashDat2(group->name);
            cp_reference_set_identifier(b->ctx, b->table_id, (int)group->id, identifier, dirty);
        }
        free(job->payload);
        free(job->ids);
        free(job->whole);
        memset(job, 0, sizeof(*job));
    }
    pending->count = 0;
    return ok;
}

/* A client script's compile asked the names for `name` in cs2 table `table`:
 * a config's name, noted as `@c<table>:<name>` with the answer (id + 1, or 0). */
static void
rv_note_name(
    void* user,
    int table,
    const char* name,
    bool found,
    int id)
{
    struct CP_ReadSet* names = user;
    struct CP_Read read;
    char path[1200];

    if( !cp_cs2_config_table(table) )
        return;
    snprintf(path, sizeof(path), "@c%d:%s", table, name);
    memset(&read, 0, sizeof(read));
    read.path = path;
    read.kind = CP_READ_FILE;
    read.found = 1;
    read.stamp = found ? (uint64_t)id + 1 : 0;
    cp_read_set_add(names, &read);
}

/* Every config name a script's compile asked for answers as it did. */
static int
rv_names_same(
    struct CP_Ctx* ctx,
    const struct CP_Unit* previous)
{
    for( int i = 0; i < previous->reads.count; i++ )
    {
        const struct CP_Read* read = &previous->reads.reads[i];
        int table = 0;
        int at = 0;

        if( strncmp(read->path, "@c", 2) != 0 )
            continue;
        if( sscanf(read->path + 2, "%d:%n", &table, &at) != 1 || at <= 0 )
            return 0;
        if( cp_cs2_lookup_now(ctx, table, read->path + 2 + at) != (int64_t)read->stamp )
            return 0;
    }
    return 1;
}

/* An asset index: today's import of every pack line, in id order. */
static int
rv_prepare_assets(struct rv_build* b)
{
    struct CP_Ctx* ctx = b->ctx;
    const char* stem_at;
    int asset = -1;
    int dirty = 0;
    int ok = 1;
    struct rv_encode_pending pending;

    memset(&pending, 0, sizeof(pending));
    pending.jobs = calloc(RV_ENCODE_BATCH, sizeof(*pending.jobs));
    assert(pending.jobs);

    /* The asset whose table this index is; two on one table are told apart by
     * the pack file's name, which is the asset's. */
    stem_at = b->index->pack_count > 0 ? strrchr(b->index->packs[0].path, '/') : NULL;
    stem_at = stem_at ? stem_at + 1 : (b->index->pack_count > 0 ? b->index->packs[0].path : "");
    for( int a = 0; a < CP_ASSET_COUNT; a++ )
    {
        size_t length = strlen(cp_asset(a)->pack);

        if( RSCache_Dat2DiskTableId(ctx->cache.disk, cp_asset(a)->table) != b->table_id )
            continue;
        if( asset < 0 || (strncmp(stem_at, cp_asset(a)->pack, length) == 0 &&
                          strcmp(stem_at + length, ".pack") == 0) )
            asset = a;
    }
    if( asset < 0 )
    {
        free(pending.jobs);
        return rv_fail(&b->pending, b->config->path, 0,
                       "index %u is no asset kind cachepack imports", b->index->id);
    }
    for( int i = 0; ok && i < b->index->group_count; i++ )
    {
        const struct RSCache_PackRevGroup* group = &b->index->groups[b->index->by_id[i]];
        uint8_t* payload = NULL;
        int payload_size = 0;
        int* ids = NULL;
        int id_count = 0;
        uint32_t* key = NULL;
        int identifier;
        int got;

        if( !(group->outputs & b->bit) )
            continue;
        /* The group's files: its line's file("...") path, or its name. */
        const char* file = group->file ? group->file : group->name;

        /* The previous build's container, when nothing this group or what
         * came before it read has moved (cp_prevbuild.h): taken whole, with
         * the file ids that build gave it, and the finish keeps it as it is. */
        if( ctx->prevbuild )
            cp_prevbuild_note_line(ctx->prevbuild, (int32_t)group->id, rv_group_line_hash(group));
        if( ctx->prevbuild )
        {
            const struct CP_Unit* previous =
                cp_prevbuild_group_reusable(ctx->prevbuild, (int32_t)group->id);
            uint32_t size = 0;

            /* The config names moved: a script is taken only when every name
             * its compile asked for answers the same. */
            if( previous && cp_prevbuild_stand_in_names_moved(ctx->prevbuild) &&
                !rv_names_same(ctx, previous) )
                previous = NULL;
            /* Inherited: the previous generation's entry, its bytes not read. */
            if( previous && rv_inheritable(b, (int)group->id) )
            {
                struct rv_group* g = &b->groups[rv_slot(b, group)];

                if( !rv_encode_flush(b, &pending, &dirty) )
                {
                    ok = 0;
                    break;
                }
                g->inherit = 1;
                g->ready = 1;
                b->groups_whole++;
                b->groups_inherited++;
                cp_prevbuild_group_reused(ctx->prevbuild, previous);
                /* The table's own format as a build from nothing gives it:
                 * that build writes this group's entry (a pass) and names it
                 * (every asset group is named, below). An index whose every
                 * group is inherited (its statements moved, nothing it packs
                 * did: a catch-up after a pack list changed) was otherwise
                 * version 1 and unnamed, the empty table's. */
                {
                    struct RSCache_ReferenceTable* table = cp_reference_ensure(ctx, b->table_id);

                    assert(table);
                    table->flags |= RSCACHE_REFTABLE_FLAG_IDENTIFIERS;
                }
                dirty = 1;
                continue;
            }
            uint8_t* bytes = previous ? cp_exact_previous_container(ctx, b->table_id,
                                                                    (int)group->id, &size)
                                      : NULL;

            if( bytes && !rv_encode_flush(b, &pending, &dirty) )
            {
                free(bytes);
                ok = 0;
                break;
            }
            if( bytes )
            {
                struct rv_group* g = &b->groups[rv_slot(b, group)];

                g->whole = bytes;
                g->whole_size = size;
                if( !cp_reference_sync(ctx, b->table_id, (int)group->id, bytes, (int)size,
                                       previous->file_count ? previous->file_ids : NULL,
                                       previous->file_count, &dirty) )
                {
                    ok = rv_fail(&b->pending, group->pack, group->line,
                                 "%s: the reference entry did not update", group->name);
                    break;
                }
                g->ready = 1;
                b->groups_whole++;
                cp_exact_passthrough(b->table_id, (int)group->id);
                cp_prevbuild_group_reused(ctx->prevbuild, previous);
                if( group->hash == RSCACHE_PACKLINE_HASH_CODE )
                    identifier = (int)group->hashcode;
                else if( group->hash == RSCACHE_PACKLINE_HASH_NAME )
                    identifier = RSCache_ArchiveNameHashDat2(group->hashname);
                else
                    identifier = RSCache_ArchiveNameHashDat2(group->name);
                cp_reference_set_identifier(ctx, b->table_id, (int)group->id, identifier, &dirty);
                continue;
            }
        }

        struct CP_ReadSet reads;
        char stem[1600];

        struct CP_ReadSet names;

        memset(&reads, 0, sizeof(reads));
        memset(&names, 0, sizeof(names));
        if( ctx->prevbuild )
            cp_track_open(&reads);
        if( ctx->prevbuild && b->scripts_index )
            RSCache_CS2_NamesObserveLookups(rv_note_name, &names);
        got = cp_asset_payload(ctx, (enum CP_AssetId)asset, (int)group->id, file, &payload,
                               &payload_size, &ids, &id_count);
        if( ctx->prevbuild && b->scripts_index )
            RSCache_CS2_NamesObserveLookups(NULL, NULL);
        if( ctx->prevbuild )
        {
            cp_track_close(&reads);
            cp_asset_path(ctx, cp_asset(asset), file, stem, sizeof(stem));
            if( got == CP_ASSET_PAYLOAD_OK && payload )
            {
                cp_prevbuild_group_built(ctx->prevbuild, (int32_t)group->id, stem, &reads, ids,
                                         id_count);
                cp_prevbuild_unit_put(ctx->prevbuild, CP_UNIT_GROUP, (int32_t)b->table_id,
                                      (int32_t)group->id, &names);
            }
        }
        cp_read_set_free(&reads);
        cp_read_set_free(&names);
        if( got != CP_ASSET_PAYLOAD_OK || !payload )
        {
            free(payload);
            free(ids);
            ok = rv_fail(&b->pending, group->pack, group->line, "%s/%s: %s", cp_asset(asset)->dir,
                         file,
                         got == CP_ASSET_PAYLOAD_DECLINED ? "the codec declined it"
                                                          : "no file in the tree");
            break;
        }
        if( cp_asset(asset)->flags & CP_ASSET_ENCRYPTED )
            key = RSCache_Dat2DiskArchiveXteaKey(ctx->cache.disk, b->table_id, (int)group->id);
        /* An all-zero key is no key (archive.c's decode says so: the square is
         * stored plain). Encrypting under it would write a square no client
         * decrypts -- OS1 has 145 such squares in xteas.json. */
        if( key && (key[0] | key[1] | key[2] | key[3]) == 0 )
            key = NULL;
        /* Compressed with the batch, side by side; the scripts' one at a time
         * (a script's compile may read an earlier one back from the cache). */
        {
            struct rv_encode_job* job = &pending.jobs[pending.count++];

            memset(job, 0, sizeof(*job));
            job->group = group;
            job->payload = payload;
            job->payload_size = (uint32_t)payload_size;
            job->ids = ids;
            job->id_count = id_count;
            if( key )
            {
                memcpy(job->key, key, sizeof(job->key));
                job->keyed = 1;
            }
        }
        if( pending.count == RV_ENCODE_BATCH || b->scripts_index )
            ok = rv_encode_flush(b, &pending, &dirty);
    }
    if( ok )
        ok = rv_encode_flush(b, &pending, &dirty);
    rv_encode_drop(&pending);
    if( ok && dirty )
        b->passes++;
    printf("  %-19s %6d archives\n", cp_asset(asset)->dir, b->groups_whole);
    return ok;
}

/* rv_index_format's question in the development store's build: is index
 * b->table_id left to the previous generation? */
static int
rv_gen_skip(
    struct rv_build* b,
    int configs)
{
    struct CP_PrevBuild* pb = b->ctx->prevbuild;

    if( !cp_prevbuild_table_untouched(pb, b->table_id) )
        return 0;
    /* An index that compiles against the stand-in's configs depends on them:
     * when the configs index was processed (its records may have moved), so
     * is this one, and its own reuse asks the stand-in's environment. */
    if( b->table_id != configs && cp_prevbuild_table_reads_stand_in(pb, b->table_id) &&
        !(b->ctx->gen_skipped & ((uint64_t)1 << configs)) )
    {
        /* The configs were processed: the index stays the previous one only
         * when what its compile sees of them did not move (the names of
         * the types it names, the params' and dbtables' groups). A record
         * field edit moves neither. */
        uint64_t env_before = 0;
        uint64_t names_before = 0;
        uint64_t names = 0;
        uint64_t env;

        if( !cp_prevbuild_stand_in_stamps(pb, b->table_id, &env_before, &names_before) )
            return 0;
        env = rv_stand_in_env(b, configs, &names);
        if( env != env_before || names != names_before )
            return 0;
    }
    /* The configs index is processed when any stand-in reader is touched. */
    if( b->table_id == configs )
    {
        for( int i = 0; i < b->config->index_count; i++ )
        {
            int t = (int)b->config->indexes[i].id;

            if( t != configs && cp_prevbuild_table_reads_stand_in(pb, t) &&
                !cp_prevbuild_table_untouched(pb, t) )
            {
                printf("torirspack: index %d is written: index %d, which compiles against it, is\n",
                       configs, t);
                return 0;
            }
        }
    }
    return 1;
}

/* TORIRSPACK_TIMES: each index's share of the client build (from its format
 * to the next index's), where a following build's seconds go. */
static void
rv_index_time(int next)
{
    static int on = -1;
    static double last;
    static int index = -1;
    double t;

    if( on < 0 )
        on = getenv("TORIRSPACK_TIMES") != NULL;
    if( !on )
        return;
#if defined(_WIN32)
    /* msvcrt's clock() is the wall time since the process began. */
    t = (double)clock() / CLOCKS_PER_SEC;
#else
    {
        struct timespec now;

        clock_gettime(CLOCK_MONOTONIC, &now);
        t = (double)now.tv_sec + (double)now.tv_nsec / 1e9;
    }
#endif
    if( index >= 0 && next != index )
        printf("torirspack: time:   index %d %.3f s\n", index, t - last);
    index = next;
    last = t;
}

static void
rv_index_format(
    void* opaque,
    const struct RSCache_PackRevConfig* config,
    int output,
    const struct RSCache_PackRevIndex* index,
    struct RSCache_PackIndexFormat* format)
{
    struct rv_build* b = opaque;
    struct CP_Ctx* ctx = b->ctx;
    int configs = RSCache_Dat2DiskTableId(ctx->cache.disk, RSCACHE_DAT2_TABLE_CONFIGS);
    int gamevals = RSCache_Dat2DiskTableId(ctx->cache.disk, RSCACHE_DAT2_TABLE_GAMEVALS);
    int ok;

    assert(config == b->config);
    assert(output == b->output);
    rv_index_time((int)index->id);
    rv_index_release(b);
    if( !b->ok )
        return;
    b->index = index;
    b->table_id = (int)index->id;
    b->groups = calloc((size_t)index->group_count + 1, sizeof(*b->groups));
    assert(b->groups);
    /* No base: the table starts empty, and the statements restate it. A
     * stand-in kept open from an earlier build (the service's) holds that
     * build's table: dropped, so its groups (and a removed one's absence)
     * are this build's alone. */
    if( ctx->rev_empty_base[0] && ctx->resident && ctx->cache.disk->tables[b->table_id] &&
        !(b->table_id == configs && ctx->stand_in_configs) )
    {
        RSCache_ReferenceTableFree(ctx->cache.disk->tables[b->table_id]);
        ctx->cache.disk->tables[b->table_id] = NULL;
    }
    if( ctx->rev_empty_base[0] )
        b->table = cp_reference_ensure(ctx, b->table_id);
    else
        b->table = RSCache_Dat2DiskReferenceTable(ctx->cache.disk, b->table_id);
    b->groups_whole = 0;
    b->groups_files = 0;
    b->types_recorded = 0;
    b->scripts_index = 0;

    /* The development store's build: an index none of the changed files
     * touched is the previous generation's, unwritten. The configs index
     * stays when an index that compiles against the configs it puts in the
     * stand-in is touched (and with it every earlier index: the stand-in is
     * filled in index order). */
    if( ctx->gen_partial && ctx->prevbuild && rv_gen_skip(b, configs) )
    {
        cp_prevbuild_carry_table(ctx->prevbuild, b->table_id);
        ctx->gen_skipped |= (uint64_t)1 << b->table_id;
        if( b->table_id == configs )
        {
            b->configs_reused = 1;
            for( int i = index->group_count - 1; i >= 0; i-- )
            {
                const struct RSCache_PackRevGroup* group = &index->groups[index->by_id[i]];

                if( !(group->outputs & b->bit) || !group->type )
                    continue;
                if( !rv_client_roots(b, group) )
                    b->ok = 0;
                break;
            }
        }
        format->skip = 1;
        printf("  index %-3u left to the previous generation: nothing it reads changed\n", index->id);
        return;
    }
    if( ctx->prevbuild )
    {
        if( b->table_id == configs )
            cp_prevbuild_configs_table(ctx->prevbuild, b->table_id);
        if( ctx->rev_empty_base[0] &&
            b->table_id == RSCache_Dat2DiskTableId(ctx->cache.disk, RSCACHE_DAT2_TABLE_CLIENTSCRIPT) )
        {
            uint64_t names = 0;
            uint64_t env = rv_stand_in_env(b, configs, &names);

            cp_prevbuild_stand_in_env(ctx->prevbuild, env, names);
            cp_prevbuild_stand_in_lookups(ctx->prevbuild);
            b->scripts_index = 1;
        }
        cp_prevbuild_index_begin(ctx->prevbuild, b->table_id);
        cp_prevbuild_note_index(ctx->prevbuild, rv_index_hash(index));
    }
    if( b->table_id == configs )
    {
        /* A kept stand-in's table as a fresh one starts. */
        if( ctx->stand_in_configs && b->table )
            b->table->version = 1;
        ok = ctx->prevbuild ? rv_reuse_configs(b) : -1;
        if( ok < 0 )
        {
            ok = rv_prepare_configs(b);
            if( ok && ctx->prevbuild )
                rv_note_config_groups(b);
        }
        ctx->stand_in_configs = ok && ctx->resident && ctx->rev_empty_base[0];
    }
    else if( b->table_id == gamevals )
        ok = rv_prepare_gamevals(b);
    else
        ok = rv_prepare_assets(b);
    if( ctx->prevbuild )
        cp_prevbuild_index_end(ctx->prevbuild);
    /* The syncs may have made the table (an index the base has none of). */
    b->table = RSCache_Dat2DiskReferenceTable(ctx->cache.disk, b->table_id);
    if( ok && !b->table )
        ok = rv_fail(&b->pending, config->path, 0, "index %u has no reference table",
                     index->id);
    if( !ok )
    {
        b->ok = 0;
        return;
    }
    format->protocol = b->table->format;
    format->version = (uint32_t)(b->table->version + b->passes);
    format->named = (b->table->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS) != 0;
    format->sizes = (b->table->flags & RSCACHE_REFTABLE_FLAG_SIZES) != 0;
    format->whirlpool = (b->table->flags & RSCACHE_REFTABLE_FLAG_WHIRLPOOL) != 0;
    format->compression = RSCACHE_ARCHIVE_COMPRESSION_GZIP;
    if( b->groups_files || b->groups_whole )
        printf("  index %-3u %6d group(s) whole, %d from files; table version %u%s\n", index->id,
               b->groups_whole, b->groups_files, format->version,
               format->named ? ", named" : "");
}

static struct rv_group*
rv_ref_group(
    struct rv_build* b,
    const struct RSCache_PackBuildRef* ref)
{
    assert(ref->index == b->index);
    return &b->groups[rv_slot(b, ref->group)];
}

static int
rv_open_group(
    void* opaque,
    const struct RSCache_PackBuildRef* ref,
    struct RSCache_PackGroupFormat* format,
    struct RSCache_PackRevError* err)
{
    struct rv_build* b = opaque;
    struct rv_group* g;
    int id = (int)ref->group->id;
    int named;

    if( !b->ok )
    {
        *err = b->pending;
        return 0;
    }
    g = rv_ref_group(b, ref);
    if( !g->ready )
        return rv_fail(err, ref->group->pack, ref->group->line, "%s: nothing supplies it",
                       ref->group->name);
    if( !RSCache_ReferenceTableHasArchive(b->table, id) && !g->has_version )
        return rv_fail(err, ref->group->pack, ref->group->line,
                       "%s: the replayed reference table has no entry for it", ref->group->name);
    named = (b->table->flags & RSCACHE_REFTABLE_FLAG_IDENTIFIERS) != 0;
    format->compression = RSCACHE_ARCHIVE_COMPRESSION_GZIP;
    /* The service's exact build: a stated group is compressed by the finish
     * the way its statement says; packed here as it is, not compressed twice. */
    if( b->ctx->resident && b->ctx->rev_empty_base[0] && cp_exact_group_stated(b->ctx, b->table_id, id) )
        format->compression = RSCACHE_ARCHIVE_COMPRESSION_NONE;
    format->version = g->has_version ? g->version
                                     : (uint32_t)RSCache_ReferenceTableVersion(b->table, id);
    format->name_hash = named && RSCache_ReferenceTableHasArchive(b->table, id)
                            ? RSCache_ReferenceTableIdentifier(b->table, id)
                            : 0;
    if( g->file_ids )
    {
        format->file_count = g->file_count;
        format->file_ids = g->file_ids;
        format->file_name_hashes = NULL;
        return 1;
    }
    /* Whole: the children are the replayed entry's. */
    {
        int count = RSCache_ReferenceTableChildCount(b->table, id);

        if( count < 1 )
            return rv_fail(err, ref->group->pack, ref->group->line,
                           "%s: the replayed entry lists no files", ref->group->name);
        g->child_ids = malloc((size_t)count * sizeof(*g->child_ids));
        assert(g->child_ids);
        for( int j = 0; j < count; j++ )
            g->child_ids[j] = (uint32_t)RSCache_ReferenceTableChildId(b->table, id, j);
        if( named )
        {
            g->child_hashes = malloc((size_t)count * sizeof(*g->child_hashes));
            assert(g->child_hashes);
            for( int j = 0; j < count; j++ )
                g->child_hashes[j] = RSCache_ReferenceTableChildNameHash(b->table, id, j);
        }
        format->file_count = count;
        format->file_ids = g->child_ids;
        format->file_name_hashes = g->child_hashes;
    }
    return 1;
}

static int
rv_whole(
    void* opaque,
    const struct RSCache_PackBuildRef* ref,
    const struct RSCache_PackGroupFormat* format,
    struct RSCache_PackWhole* whole,
    struct RSCache_PackRevError* err)
{
    struct rv_build* b = opaque;
    struct rv_group* g = rv_ref_group(b, ref);
    int id = (int)ref->group->id;
    int trailer = 0;
    uint32_t body;

    (void)format;
    if( !g->whole )
        return 1;
    /* The replay's CRC covers the container without its trailer, as PackBuild's. */
    body = g->whole_size;
    if( g->whole_size >= 5 )
    {
        uint32_t length = ((uint32_t)g->whole[1] << 24) | ((uint32_t)g->whole[2] << 16) |
                          ((uint32_t)g->whole[3] << 8) | (uint32_t)g->whole[4];
        uint32_t header = g->whole[0] == RSCACHE_ARCHIVE_COMPRESSION_NONE ? 5 : 9;

        if( (uint64_t)header + length <= g->whole_size )
        {
            body = header + length;
            trailer = (int)(g->whole_size - body);
        }
    }
    (void)trailer;
    if( (int)RSCache_Crc32Buffer(g->whole, body) != RSCache_ReferenceTableCrc(b->table, id) )
        return rv_fail(err, ref->group->pack, ref->group->line,
                       "%s: the replayed reference entry's CRC is not the bytes'",
                       ref->group->name);
    whole->data = g->whole;
    whole->size = g->whole_size;
    whole->payload_size =
        (b->table->flags & RSCACHE_REFTABLE_FLAG_SIZES)
            ? (uint32_t)RSCache_ReferenceTableUncompressed(b->table, id)
            : 0;
    return 1;
}

static int
rv_file(
    void* opaque,
    const struct RSCache_PackBuildRef* ref,
    uint32_t file_id,
    const struct RSCache_PackRevRecord* record,
    const uint8_t** data,
    uint32_t* size,
    struct RSCache_PackRevError* err)
{
    struct rv_build* b = opaque;
    struct rv_group* g = rv_ref_group(b, ref);
    const uint32_t* at;

    (void)record;
    at = g->file_ids ? bsearch(&file_id, g->file_ids, (size_t)g->file_count, sizeof(file_id),
                               rv_id_cmp)
                     : NULL;
    if( !at )
        return rv_fail(err, ref->group->pack, ref->group->line, "%s has no file %u",
                       ref->group->name, file_id);
    *data = g->file_data[at - g->file_ids];
    *size = g->file_sizes[at - g->file_ids];
    return 1;
}

static int
rv_inherit(
    void* opaque,
    const struct RSCache_PackBuildRef* ref)
{
    struct rv_build* b = opaque;

    return b->groups && rv_ref_group(b, ref)->inherit;
}

static void
rv_close_group(
    void* opaque,
    const struct RSCache_PackBuildRef* ref)
{
    struct rv_build* b = opaque;

    /* Written: its bytes are not needed again. */
    rv_group_release(rv_ref_group(b, ref));
}

/* Whether `output` packs any config type (an output with no index 2 merges
 * no server section, so it says nothing about the list). */
static int
rv_packed_configs(
    const struct RSCache_PackRevConfig* config,
    int output)
{
    for( int i = 0; i < config->index_count; i++ )
    {
        if( config->indexes[i].id != 2 )
            continue;
        for( int p = 0; p < config->indexes[i].pack_count; p++ )
        {
            if( config->indexes[i].packs[p].output == output )
                return 1;
        }
    }
    return 0;
}

static int
rv_string_compare(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

/* CACHEPACK_CLIENT_KEYS_WRITE: the list this tree needs today, sorted and
 * once each, and beside it the lines that only repeat the cache's value. */
static void
rv_client_keys_write(struct CP_Ctx* ctx)
{
    char equal_path[1100];
    FILE* f;

    qsort(ctx->ck_found, (size_t)ctx->ck_found_count, sizeof(char*), rv_string_compare);
    f = fopen(ctx->client_keys_write, "w");
    assert(f);
    for( int i = 0; i < ctx->ck_found_count; i++ )
    {
        if( i > 0 && strcmp(ctx->ck_found[i], ctx->ck_found[i - 1]) == 0 )
            continue;
        fprintf(f, "%s\n", ctx->ck_found[i]);
    }
    fclose(f);
    qsort(ctx->ck_equal, (size_t)ctx->ck_equal_count, sizeof(char*), rv_string_compare);
    snprintf(equal_path, sizeof(equal_path), "%s.equal", ctx->client_keys_write);
    f = fopen(equal_path, "w");
    assert(f);
    for( int i = 0; i < ctx->ck_equal_count; i++ )
    {
        if( i > 0 && strcmp(ctx->ck_equal[i], ctx->ck_equal[i - 1]) == 0 )
            continue;
        fprintf(f, "%s\n", ctx->ck_equal[i]);
    }
    fclose(f);
    printf("client keys: %d entr%s written to %s, %d line(s) equal to the cache's to %s\n",
           ctx->ck_found_count, ctx->ck_found_count == 1 ? "y" : "ies", ctx->client_keys_write,
           ctx->ck_equal_count, equal_path);
}

int
cp_rev_build(
    struct CP_Ctx* ctx,
    const struct RSCache_PackRevConfig* config,
    const char* output,
    const char* out_dir,
    uint32_t* out_master_crc,
    struct RSCache_PackRevError* err)
{
    struct rv_build b;
    struct RSCache_PackSource source;
    struct RSCache_PackBuildOptions options;
    int ok;

    assert(ctx);
    assert(config);
    assert(output);
    assert(out_dir);
    assert(out_master_crc);
    assert(err);
    assert(g_rv.open);
    assert(ctx->cache_open);
    /* A resident ctx's clientscript state may be a build old. */
    if( ctx->resident )
        cp_cs2_states_drop();
    memset(err, 0, sizeof(*err));
    memset(&b, 0, sizeof(b));
    b.ctx = ctx;
    b.config = config;
    b.output = RSCache_PackRevOutputNamed(config, output);
    if( b.output < 0 )
        return rv_fail(err, config->path, 0, "no output named %s", output);
    b.bit = 1u << b.output;
    b.ok = 1;

    memset(&source, 0, sizeof(source));
    source.ctx = &b;
    source.open_group = rv_open_group;
    source.group = rv_whole;
    source.file = rv_file;
    source.close_group = rv_close_group;
    source.inherit = rv_inherit;
    memset(&options, 0, sizeof(options));
    options.ctx = &b;
    options.index_format = rv_index_format;
    options.trailer = 0;
    if( ctx->gen_partial )
        options.previous_table = rv_previous_table;

    if( ctx->client_keys_on )
        memset(ctx->client_key_hits, 0, (size_t)ctx->client_key_count);
    ok = RSCache_PackBuild(config, output, &source, out_dir, &options, out_master_crc, err);
    rv_index_time(-1);
    rv_index_release(&b);
    RSCache_Dat2DiskFree(b.previous);
    if( b.groups_inherited )
        printf("  %d group(s) inherited from the previous generation\n", b.groups_inherited);
    /* An entry no server section states any more is stale: the list only
     * shrinks, and an entry nothing needs is one the owner would rule on for
     * nothing. Checked after an output that packed config records. */
    if( ok && b.ok && ctx->client_keys_on && !b.configs_reused &&
        rv_packed_configs(config, b.output) )
    {
        int stale = 0;

        for( int i = 0; i < ctx->client_key_count; i++ )
        {
            if( ctx->client_key_hits[i] )
                continue;
            if( stale < 20 )
                fprintf(stderr, "cachepack: %s: `%s` is stated by no server section any more: "
                                "delete this entry\n",
                        ctx->client_keys_path, ctx->client_keys[i]);
            stale++;
        }
        if( stale )
        {
            ok = 0;
            snprintf(err->message, sizeof(err->message),
                     "%d stale entr%s in %s (see above)", stale, stale == 1 ? "y" : "ies",
                     ctx->client_keys_path);
        }
    }
    if( ok && b.ok && ctx->client_keys_write[0] )
        rv_client_keys_write(ctx);
    if( !b.ok && !err->message[0] )
        *err = b.pending;
    if( b.listed_absent )
        printf("Layout: %d record(s) listed for %s with no record in the tree or the base "
               "(left out, as today's pack leaves them)\n",
               b.listed_absent, output);
    return ok && b.ok;
}
