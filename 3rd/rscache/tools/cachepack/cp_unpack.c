#include <assert.h>
#include "cachepack.h"
#include "rscache_nameids.h"
#include "cp_order.h"
#include "cp_text.h"
#include "cp_unpack.h"
#include "rscache_treehome.h"
#include "cp_organize.h"
#include "cp_merge.h"
#include "cp_assets.h"
#include "tool_posix_compat.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define cp_mkdir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define cp_mkdir(p) mkdir(p, 0755)
#endif

/*
 * The unpack driver — LostCity's engine/tools/unpack/config/Unpack.ts.
 *
 * The reference walks a fixed list of types, reads each one's `.idx`/`.dat` pair,
 * calls a per-type function that turns a record into lines, reorders those lines
 * for readability, and appends them to `all.<type>`. This does the same, with two
 * differences forced by the era: the records live in one archive per type rather
 * than in an idx/dat pair, and the names come from the cache instead of being
 * invented.
 *
 * Names are seeded for *every* type before *any* type is written. A loc names the
 * sequence it animates with, and that sequence's name has to already exist when
 * the loc is written — otherwise the loc would get `seq_1234` and the seq file,
 * written later, would call the same record `swarm_walk`, and the pack would then
 * hold both.
 *
 * ## Revision diffs (`--compare`)
 *
 * LostCity's Unpack.ts compares the new cache against the previous built pack and
 * writes only deltas under `scripts/_unpack/<rev>/`. Here the equivalent is:
 *
 *   - the flag form (`unpack --cache`, a scratch --src) always rewrites its
 *     whole-tree export, the dump `scripts/_unpack/<rev>/all.<type>`
 *     (cp_layout_dump_file), from the *new* cache (tree matches bytes); the
 *     stored opcode orders are tables, `configs/<rev>/all.<type>.order`
 *   - when `--compare` is set, also write beside the export:
 *       all.<type>.new     ids present only in the new cache
 *       all.<type>.merge   ids whose unpacked text differs (new block, then old)
 *       stale.<type>.pack  pack lines whose ids are gone from the new cache
 */

static int
ensure_dir(const char* path)
{
    struct stat st;
    if( stat(path, &st) == 0 )
        return S_ISDIR(st.st_mode) ? 0 : -1;
    /*
     * EEXIST is success. That is the ordinary mkdir -p rule (another process
     * may have won the race), and on Windows it is also what makes an ABSOLUTE
     * path work at all: the callers below split on '/' from index 1, so the
     * first component of "C:/Users/..." is the bare drive designator "C:",
     * where MSVCRT's stat() fails with ENOENT and _mkdir() then fails with
     * EEXIST. Without this, every absolute path is an error.
     */
    if( cp_mkdir(path) == 0 )
        return 0;
    return errno == EEXIST ? 0 : -1;
}

/** mkdir -p for a path with at most a few components under srcdir. */
static int
ensure_dir_p(const char* path)
{
    char buf[1200];
    snprintf(buf, sizeof(buf), "%s", path);
    size_t len = strlen(buf);
    for( size_t i = 1; i < len; i++ )
    {
        if( buf[i] != '/' )
            continue;
        buf[i] = '\0';
        if( ensure_dir(buf) != 0 )
            return -1;
        buf[i] = '/';
    }
    return ensure_dir(path);
}

/**
 * Reorder a record's lines the way the reference does: identity first, then the
 * bulky repeated blocks, then everything else in source order.
 *
 * Purely for reading. `name` and `desc` are what someone scanning the file is
 * looking for, and a wall of forty `model` lines between them and the rest makes
 * the file unusable. The packer does not care about order.
 */
static void
reorder(struct CP_Lines* lines)
{
    char** head = NULL;
    char** models = NULL;
    char** recols = NULL;
    char** rest = NULL;
    int nhead = 0, nmodels = 0, nrecols = 0, nrest = 0;

    head = malloc((size_t)lines->count * sizeof(char*));
    models = malloc((size_t)lines->count * sizeof(char*));
    recols = malloc((size_t)lines->count * sizeof(char*));
    rest = malloc((size_t)lines->count * sizeof(char*));
    if( !head || !models || !recols || !rest )
    {
        free(head);
        free(models);
        free(recols);
        free(rest);
        return;
    }

    for( int i = 0; i < lines->count; i++ )
    {
        char* line = lines->lines[i];
        if( strncmp(line, "name=", 5) == 0 || strncmp(line, "desc=", 5) == 0 )
            head[nhead++] = line;
        else if( strncmp(line, "model", 5) == 0 || strncmp(line, "shape", 5) == 0 ||
                 strncmp(line, "head", 4) == 0 )
            models[nmodels++] = line;
        else if( strncmp(line, "recol", 5) == 0 || strncmp(line, "retex", 5) == 0 )
            recols[nrecols++] = line;
        else
            rest[nrest++] = line;
    }

    int w = 0;
    for( int i = 0; i < nhead; i++ )
        lines->lines[w++] = head[i];
    for( int i = 0; i < nmodels; i++ )
        lines->lines[w++] = models[i];
    for( int i = 0; i < nrecols; i++ )
        lines->lines[w++] = recols[i];
    for( int i = 0; i < nrest; i++ )
        lines->lines[w++] = rest[i];

    free(head);
    free(models);
    free(recols);
    free(rest);
}

static int
lines_equal(
    const struct CP_Lines* a,
    const struct CP_Lines* b)
{
    if( a->count != b->count )
        return 0;
    for( int i = 0; i < a->count; i++ )
    {
        if( strcmp(a->lines[i], b->lines[i]) != 0 )
            return 0;
    }
    return 1;
}

static int
unpack_record(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const uint8_t* record,
    int size,
    struct CP_Lines* lines)
{
    const struct CP_Type* type = cp_type(type_id);
    char where[32];

    cp_lines_clear(lines);
    if( !type->unpack(ctx, id, record, size, lines) )
        return 0;
    /* A record from the client cache states none of the server's keys: each is
     * `key=default`, exactly as an unstated client key is. */
    cp_keys_add_server_defaults(ctx, type, cp_ctx_fields(ctx, type_id), lines);
    /* The emitter wrote every key, or this record is not written at all. */
    snprintf(where, sizeof(where), "id %d", id);
    if( !cp_keys_check_lines_full(ctx, type, cp_ctx_fields(ctx, type_id), where, lines) )
        return 0;
    reorder(lines);
    return 1;
}

/* The order file's header: which records have a row (cp_order.h). */
static void
order_header(
    FILE* out,
    enum CP_TypeId type_id)
{
    const char* name = cp_type(type_id)->name;

    if( cp_order_full_rows(type_id) )
        fprintf(out,
                "// The stored opcode order of every %s record, by id: the opcodes the cache\n"
                "// stated, in the order it stored them. Grammar: cp_order.h.\n\n",
                name);
    else
        fprintf(out,
                "// The stored opcode order of each %s record whose cache bytes are not what\n"
                "// pack writes from its text, by id. Grammar: cp_order.h.\n\n",
                name);
}

/*
 * What pack writes for record `id`: its text, as pack reads it, encoded.
 * Returns the size, or 0.
 */
static uint32_t
order_pack_text(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const char* name,
    const uint8_t* record,
    int size,
    uint8_t* out)
{
    const struct CP_Type* type = cp_type(type_id);
    struct CP_Lines lines;
    struct CP_ConfigFile file;
    size_t text_size = 0;
    uint32_t written = 0;
    char* text;

    cp_lines_init(&lines);
    /* The record's text without the server keys, as `verify` packs it: pack
     * hands the client encoder the client view, which has none. */
    if( !type->unpack(ctx, id, record, size, &lines) )
    {
        cp_lines_free(&lines);
        return 0;
    }
    text = cp_lines_to_string(&lines, name, &text_size);
    assert(text);
    cp_lines_free(&lines);
    if( cp_config_file_load_memory(&file, text, text_size, type->name) )
    {
        if( file.count == 1 )
            written = type->pack(ctx, id, &file.configs[0], out, 64 * 1024);
        cp_config_file_free(&file);
    }
    free(text);
    return written;
}

static void
report_stale_names(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_Group* group,
    const char* unpack_dir)
{
    const struct CP_Type* type = cp_type(type_id);
    struct LC_Pack* pack = &ctx->names.packs[type_id];
    int stale = 0;
    int wrote = 0;
    FILE* out = NULL;
    char path[1400];

    LC_PACK_FOR_EACH(pack, id)
    {
        if( !lc_pack_name(pack, id)[0] )
            continue;
        if( cp_group_find_id(group, id) >= 0 )
            continue;
        if( unpack_dir && !out )
        {
            snprintf(path, sizeof(path), "%s/stale.%s.pack", unpack_dir, type->name);
            out = fopen(path, "wb");
            if( out )
            {
                wrote = 1;
                fprintf(out,
                        "// Pack lines whose ids are absent from the new cache.\n"
                        "// Names are preserved (scripts may still refer to them);\n"
                        "// review and remove once nothing references them.\n\n");
            }
        }
        if( out )
            fprintf(out, "%d=%s\n", id, lc_pack_name(pack, id));
        stale++;
    }
    if( out )
        fclose(out);
    if( !stale )
        return;
    if( wrote )
        printf("            %6d stale pack names -> %s/stale.%s.pack\n", stale,
               unpack_dir + strlen(ctx->srcdir) + 1, type->name);
    else
        printf("            %6d stale pack names (ids gone from cache; names kept)\n", stale);
}

static int
unpack_type(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id)
{
    const struct CP_Type* type = cp_type(type_id);

    struct CP_Group group;
    if( !cp_group_open(ctx, type_id, &group) )
    {
        printf("  %-11s absent\n", type->name);
        return 1;
    }

    struct CP_Group compare_group;
    int have_compare = 0;
    memset(&compare_group, 0, sizeof(compare_group));
    if( ctx->compare_open )
    {
        have_compare = cp_group_open_disk(ctx, &ctx->compare, type_id, &compare_group);
        if( !have_compare )
            printf("  %-11s compare: absent in --compare cache\n", type->name);
    }

    /* The export is the revision's dump, scripts/_unpack/<rev>/all.<type>
     * (cp_layout_dump_file); its comparison files go beside it. */
    char path[1400];
    char unpack_dir[1200];
    {
        char rel[256];

        cp_layout_dump_dir(rel, sizeof(rel), ctx->rev_name);
        snprintf(unpack_dir, sizeof(unpack_dir), "%s/%s", ctx->srcdir, rel);
        unpack_dir[strlen(unpack_dir) - 1] = '\0'; /* the folder, without its `/` */
    }
    snprintf(path, sizeof(path), "%s/all.%s", unpack_dir, type->name);
    FILE* out = fopen(path, "wb");
    if( !out )
    {
        fprintf(stderr, "cachepack: cannot write %s: %s\n", path, strerror(errno));
        cp_group_free(&group);
        if( have_compare )
            cp_group_free(&compare_group);
        return 0;
    }

    fprintf(out, "// Unpacked by cachepack from a %s cache.\n", type->name);
    if( type->flags & CP_TYPE_LOSSY )
        fprintf(out,
                "// This type is lossy: the decoder consumes fields it does not store, so a\n"
                "// repack is a valid record with less in it than the source had.\n");
    if( type->flags & CP_TYPE_NO_ENCODER )
        fprintf(out, "// Read-only: rscache has no encoder for this type, so `pack` skips it.\n");
    fputc('\n', out);

    FILE* new_out = NULL;
    FILE* merge_out = NULL;

    struct CP_Lines lines;
    struct CP_Lines compare_lines;
    cp_lines_init(&lines);
    cp_lines_init(&compare_lines);

    /* The order each record's opcodes were stored in, where it is not pack's. */
    FILE* order_out = NULL;
    struct CP_OrderStats order_stats;
    uint8_t* order_buffer = NULL;
    memset(&order_stats, 0, sizeof(order_stats));
    if( cp_order_type_has(ctx, type_id) && !(type->flags & CP_TYPE_NO_ENCODER) )
    {
        char dir[1200];
        snprintf(dir, sizeof(dir), "%s/configs/%s", ctx->srcdir, ctx->rev_name);
        ensure_dir(dir);
        cp_order_path(ctx, type->name, path, sizeof(path));
        order_out = fopen(path, "wb");
        if( !order_out )
        {
            fprintf(stderr, "cachepack: cannot write %s: %s\n", path, strerror(errno));
            exit(1);
        }
        order_header(order_out, type_id);
        order_buffer = malloc(64 * 1024);
        assert(order_buffer);
    }

    int written = 0;
    int refused = 0;
    int n_new = 0;
    int n_merge = 0;
    for( int i = 0; i < group.count; i++ )
    {
        int id = group.ids ? group.ids[i] : i;
        int size = 0;
        const uint8_t* record = cp_group_record(&group, i, &size);
        if( !record )
            continue;

        if( !unpack_record(ctx, type_id, id, record, size, &lines) )
        {
            /* Not written, so a pack from this text would lose the record: the
             * run fails below, after the rest are written for diagnosis. */
            fprintf(stderr, "cachepack: %s %d failed to unpack\n", type->name, id);
            refused++;
            continue;
        }
        const char* name = cp_name_ensure(ctx, type_id, id);
        cp_lines_write(&lines, name, out);
        written++;
        if( order_out )
        {
            uint32_t packed = order_pack_text(ctx, type_id, id, name, record, size, order_buffer);
            if( packed == 0 )
            {
                fprintf(stderr, "cachepack: %s %d: its text does not pack\n", type->name, id);
                order_stats.failed++;
            }
            else
                cp_order_unpack_record(ctx, type_id, id, record, size, order_buffer,
                                       (int)packed, order_out, &order_stats);
        }

        if( !have_compare )
            continue;

        int cmp_index = cp_group_find_id(&compare_group, id);
        if( cmp_index < 0 )
        {
            if( !new_out )
            {
                snprintf(path, sizeof(path), "%s/all.%s.new", unpack_dir, type->name);
                new_out = fopen(path, "wb");
                if( new_out )
                    fprintf(new_out,
                            "// Ids present in the new cache but not the --compare cache.\n\n");
            }
            if( new_out )
            {
                cp_lines_write(&lines, name, new_out);
                n_new++;
            }
            continue;
        }

        int cmp_size = 0;
        const uint8_t* cmp_record = cp_group_record(&compare_group, cmp_index, &cmp_size);
        if( !cmp_record ||
            !unpack_record(ctx, type_id, id, cmp_record, cmp_size, &compare_lines) )
            continue;

        if( lines_equal(&lines, &compare_lines) )
            continue;

        if( !merge_out )
        {
            snprintf(path, sizeof(path), "%s/all.%s.merge", unpack_dir, type->name);
            merge_out = fopen(path, "wb");
            if( merge_out )
                fprintf(merge_out,
                        "// Records whose unpacked text differs from the --compare cache.\n"
                        "// Each pair is: new block, then old block (LostCity Unpack.ts shape).\n\n");
        }
        if( merge_out )
        {
            fprintf(merge_out, "// --------\n");
            cp_lines_write(&lines, name, merge_out);
            cp_lines_write(&compare_lines, name, merge_out);
            n_merge++;
        }
    }

    cp_lines_free(&lines);
    cp_lines_free(&compare_lines);
    fclose(out);
    if( order_out )
    {
        fclose(order_out);
        free(order_buffer);
        printf("  %-11s %6d records in stored order -> configs/%s/all.%s.order "
               "(%d aliased opcodes; %d repeated statements in %d records; %d unordered)\n",
               type->name, order_stats.records, ctx->rev_name, type->name, order_stats.aliases,
               order_stats.raw, order_stats.raw_records, order_stats.failed);
        if( order_stats.failed )
        {
            cp_group_free(&group);
            if( have_compare )
                cp_group_free(&compare_group);
            return 0;
        }
    }
    if( new_out )
        fclose(new_out);
    if( merge_out )
        fclose(merge_out);

    {
        const char* rel = unpack_dir + strlen(ctx->srcdir) + 1;

        printf("  %-11s %6d records -> %s/all.%s\n", type->name, written, rel, type->name);
        if( have_compare && n_new )
            printf("            %6d new ids     -> %s/all.%s.new\n", n_new, rel, type->name);
        if( have_compare && n_merge )
            printf("            %6d changed     -> %s/all.%s.merge\n", n_merge, rel, type->name);
    }
    if( refused )
    {
        fprintf(stderr, "cachepack: %s: %d record(s) failed to unpack and are missing from "
                "the text\n", type->name, refused);
        if( have_compare )
            cp_group_free(&compare_group);
        cp_group_free(&group);
        return 0;
    }
    if( have_compare )
    {
        report_stale_names(ctx, type_id, &group, unpack_dir);
        cp_group_free(&compare_group);
    }
    else
    {
        /* Without --compare there is still value in knowing pack lines that
         * point at ids the cache no longer carries. */
        report_stale_names(ctx, type_id, &group, NULL);
    }

    cp_group_free(&group);
    return 1;
}

/**
 * CRC-32 and byte count of one file, streamed.
 *
 * A `main_file_cache.dat2` runs to a gigabyte or more, so this reads in chunks
 * rather than mapping the file. Returns 0 when the file cannot be read, which is
 * reported rather than treated as a checksum of zero — "no checksum" and "this
 * checksum" are different claims.
 */
static int
file_digest(
    const char* path,
    uint32_t* out_crc,
    unsigned long long* out_size)
{
    FILE* in = fopen(path, "rb");
    if( !in )
        return 0;

    uint8_t* chunk = malloc(1u << 20);
    if( !chunk )
    {
        fclose(in);
        return 0;
    }

    uint32_t crc = 0;
    unsigned long long total = 0;
    size_t got;
    while( (got = fread(chunk, 1, 1u << 20, in)) > 0 )
    {
        crc = RSCache_Crc32(crc, chunk, got);
        total += got;
    }
    int ok = ferror(in) == 0;
    free(chunk);
    fclose(in);
    if( !ok )
        return 0;
    *out_crc = crc;
    *out_size = total;
    return 1;
}

static void
write_meta(struct CP_Ctx* ctx)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s/meta.ini", ctx->srcdir);
    FILE* out = fopen(path, "wb");
    if( !out )
        return;
    /* So `pack` does not have to be told again which cache this came from —
     * packing with a different profile writes records the target client
     * misreads, and the profile is not recoverable from the text. */
    fprintf(out, "[cache]\n");
    fprintf(out, "game = %d\n", ctx->profile.game);
    fprintf(out, "epoch = %d\n", ctx->profile.epoch);
    fprintf(out, "revision = %d\n", ctx->profile.revision);
    fprintf(out, "quirks = %u\n", ctx->profile.quirks);
    if( ctx->rev_name[0] )
        fprintf(out, "rev_name = %s\n", ctx->rev_name);

    /*
     * Which cache this tree was decoded from.
     *
     * The export border is crossed exactly once and whatever the decoder does not
     * model is dropped there, so the pristine cache is archived and the tree is
     * treated as derived (docs/archive/2026-07/CONTENT_PACK_PLAN.md §0). That only pays off if
     * "derived from which one" survives — a revision number does not distinguish
     * two builds of the same rev, and nothing else in the tree records it. The
     * checksum is over `main_file_cache.dat2` alone: the idx files are an index
     * over it, so a dat2 that matches is the same data.
     */
    if( ctx->cache_dir[0] )
    {
        char dat2[1300];
        uint32_t crc = 0;
        unsigned long long size = 0;

        fprintf(out, "\n[source]\n");
        fprintf(out, "dir = %s\n", ctx->cache_dir);
        snprintf(dat2, sizeof(dat2), "%s/main_file_cache.dat2", ctx->cache_dir);
        if( file_digest(dat2, &crc, &size) )
        {
            fprintf(out, "dat2_size = %llu\n", size);
            fprintf(out, "dat2_crc32 = %08x\n", crc);
        }
        else
        {
            fprintf(out, "; main_file_cache.dat2 could not be read — no checksum\n");
            fprintf(stderr, "cachepack: cannot checksum %s; meta.ini records no dat2 identity\n",
                    dat2);
        }
    }
    fclose(out);
}

int
cp_unpack_run(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel)
{
    char dir[1200];
    if( ensure_dir(ctx->srcdir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", ctx->srcdir);
        return 0;
    }
    /* The tables folder, configs/<rev>/ (cp_tree_dir: the stored opcode
     * orders), and the dump's, scripts/_unpack/<rev>/ (the records). */
    cp_tree_dir(dir, sizeof(dir), ctx->srcdir, "configs");
    if( ensure_dir_p(dir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", dir);
        return 0;
    }
    {
        char rel[256];

        cp_layout_dump_dir(rel, sizeof(rel), ctx->rev_name);
        snprintf(dir, sizeof(dir), "%s/%s", ctx->srcdir, rel);
        if( ensure_dir_p(dir) != 0 )
        {
            fprintf(stderr, "cachepack: cannot create %s\n", dir);
            return 0;
        }
    }
    /* The names folder, pack/<rev>/ (cp_tree_dir), two levels below srcdir. */
    cp_tree_dir(dir, sizeof(dir), ctx->srcdir, "pack");
    if( ensure_dir_p(dir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", dir);
        return 0;
    }

    printf("Seeding names from the cache's gameval table...\n");
    cp_names_seed_from_cache(ctx);

    int named = 0;
    for( int i = 0; i < CP_TYPE_COUNT; i++ )
    {
        if( ctx->names.from_gameval[i] )
            named++;
    }
    printf("  %d of %d types carry content names; the rest use <type>_<id>\n", named,
           CP_TYPE_COUNT);
    printf("  existing pack names are kept (re-unpack never renames)\n");

    if( ctx->compare_open )
        printf("Comparing against previous cache; deltas beside the export in the dump's folder\n");

    printf("Unpacking configs into %s\n", ctx->srcdir);
    for( int i = 0; i < CP_TYPE_COUNT; i++ )
    {
        if( !sel->all && !(sel->mask & (1u << i)) )
            continue;
        if( !unpack_type(ctx, i) )
            return 0;
    }

    if( !cp_names_save(&ctx->names, ctx->srcdir) )
        return 0;
    write_meta(ctx);
    cp_names_report_coverage(ctx);

    printf("Done. %d short decodes, %d unresolved names.\n", ctx->warn_short_decode,
           ctx->warn_unresolved_name);
    if( ctx->compare_open )
        printf("Review the dump's .new, .merge and stale files before absorbing server overlays "
               "for the new rev.\n");
    return 1;
}

/* ==== the `_unpack` dump (cp_unpack.h, docs/UNPACK.md) ==================== */

/** Drop every line that says the record does not state the key (`key=default`):
 *  the dump holds what the cache states and nothing else. `key=empty` (a list
 *  stated with no entries) is a statement and stays. */
/*
 * A revision's server-field table: `pack/<rev>/<type>.serverfields`, one
 * `key=value` line per server field of the type (`param=<name>,<value>` for a
 * field the register spells as a param), the value every record of the dump
 * states. It is the one-shot generator's common values (the retired
 * server_fields.generated.<type>): a record whose server fields are all the
 * table's is fully described by the dump; one that differs lives in a home.
 * No file: the server fields are `key=default`, as the export wrote them.
 */
struct ServerTable
{
    int loaded;
    int present;
    struct CP_Lines lines;
};

static struct ServerTable g_server_tables[CP_TYPE_COUNT];

static const struct CP_Lines*
server_table(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id)
{
    struct ServerTable* table = &g_server_tables[type_id];
    char path[1400];
    char line[4096];
    FILE* in;

    if( table->loaded )
        return table->present ? &table->lines : NULL;
    table->loaded = 1;
    cp_lines_init(&table->lines);
    snprintf(path, sizeof(path), "%s/pack/%s/%s.serverfields", ctx->srcdir, ctx->rev_name,
             cp_type(type_id)->name);
    in = fopen(path, "rb");
    if( !in )
        return NULL;
    table->present = 1;
    while( fgets(line, sizeof(line), in) )
    {
        size_t n = strcspn(line, "\r\n");

        line[n] = '\0';
        if( n == 0 || line[0] == ';' || line[0] == '#' || (line[0] == '/' && line[1] == '/') )
            continue;
        if( !strchr(line, '=') )
        {
            fprintf(stderr, "cachepack: %s: `%s` is not `key=value`\n", path, line);
            exit(1);
        }
        cp_lines_addf(&table->lines, "%s", line);
    }
    fclose(in);
    return &table->lines;
}

static int
line_is_param(const char* line)
{
    return strncmp(line, "param=", 6) == 0;
}

/* A `param=` or `server_param=` line's text after its `=`, else NULL. */
static const char*
line_param_value(const char* line)
{
    if( strncmp(line, "param=", 6) == 0 )
        return line + 6;
    if( strncmp(line, "server_param=", 13) == 0 )
        return line + 13;
    return NULL;
}

/* Is param `name` (the part of `[server_]param=<name>,...` before the comma)
 * stated in `lines`? */
static int
lines_state_param(
    const struct CP_Lines* lines,
    const char* table_line)
{
    const char* name = line_param_value(table_line);
    size_t length = strcspn(name, ",");

    for( int i = 0; i < lines->count; i++ )
    {
        const char* value = lines->lines[i] + 6;

        if( line_is_param(lines->lines[i]) && strncmp(value, name, length) == 0 &&
            value[length] == ',' )
            return 1;
    }
    return 0;
}

/*
 * The server fields of a dump block: the table's lines (server_table), or
 * `key=default` for each when the revision has no table. A table param joins
 * the record's param map where its params are (it replaces a `param=default`
 * marker), and never overrides a param the cache stores.
 */
static void
add_server_fields(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    struct CP_Lines* lines)
{
    const struct CP_Lines* table = server_table(ctx, type_id);
    struct CP_Lines out;
    int params_at = -1;

    if( !table )
    {
        cp_keys_add_server_defaults(ctx, cp_type(type_id), cp_ctx_fields(ctx, type_id), lines);
        return;
    }
    cp_lines_init(&out);
    for( int i = 0; i < lines->count; i++ )
    {
        if( line_is_param(lines->lines[i]) )
            params_at = i;
    }
    /* The table's params follow the cache's (a `param=default` marker stays:
     * the client gets none); the table states them `server_param`, the
     * server's alone (docs/ORGANIZE.md, "The server's own params"). */
    for( int i = 0; i < lines->count; i++ )
    {
        cp_lines_addf(&out, "%s", lines->lines[i]);
        if( i != params_at )
            continue;
        for( int t = 0; t < table->count; t++ )
        {
            if( !line_param_value(table->lines[t]) || lines_state_param(lines, table->lines[t]) )
                continue;
            cp_lines_addf(&out, "%s", table->lines[t]);
        }
    }
    for( int t = 0; t < table->count; t++ )
    {
        if( !line_param_value(table->lines[t]) )
            cp_lines_addf(&out, "%s", table->lines[t]);
    }
    cp_lines_clear(lines);
    for( int i = 0; i < out.count; i++ )
        cp_lines_addf(lines, "%s", out.lines[i]);
    cp_lines_free(&out);
}

/** A record's dump block lines: every key of the type, as the export wrote
 *  them (`key=default` where the cache states nothing), the server fields
 *  from the revision's table, in the unpack's reading order (reorder). */
static int
dump_lines(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const uint8_t* record,
    int size,
    struct CP_Lines* lines)
{
    const struct CP_Type* type = cp_type(type_id);
    char where[32];

    cp_lines_clear(lines);
    if( !type->unpack(ctx, id, record, size, lines) )
        return 0;
    add_server_fields(ctx, type_id, lines);
    /* Every key stated, client and server: a block with an absent field is
     * not written (the table must state every server field of the type). */
    snprintf(where, sizeof(where), "id %d", id);
    if( !cp_keys_check_lines_full(ctx, type, cp_ctx_fields(ctx, type_id), where, lines) )
    {
        fprintf(stderr, "cachepack: %s %d: the dump block does not state every field (is "
                        "pack/%s/%s.serverfields missing one?)\n",
                type->name, id, ctx->rev_name, type->name);
        return 0;
    }
    reorder(lines);
    return 1;
}

const struct CP_Lines*
cp_unpack_server_table(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id)
{
    assert(ctx);
    return server_table(ctx, type_id);
}

int
cp_unpack_dump_block(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const char* name,
    struct CP_Lines* lines)
{
    const struct CP_Type* type = cp_type(type_id);

    assert(ctx);
    assert(name);
    assert(lines);
    add_server_fields(ctx, type_id, lines);
    if( !cp_keys_check_lines_full(ctx, type, cp_ctx_fields(ctx, type_id), name, lines) )
        return 0;
    reorder(lines);
    return 1;
}

/* The names `--organized` says live in a home of their own: (type, name),
 * sorted, looked up by bsearch. */
struct OrganizedName
{
    int type;
    char* name;
    /* The home block (for the value check), or -1 (a parked file's). */
    int file;
    int block;
};

struct Organized
{
    struct OrganizedName* names;
    int count;
    int capacity;
    /* Every listed home, parsed: a home block's client keys are checked
     * against the cache's record (dump_type). */
    struct CP_ConfigFile* files;
    int file_count;
    long value_errors;
};

static int
organized_cmp(
    const void* a,
    const void* b)
{
    const struct OrganizedName* x = a;
    const struct OrganizedName* y = b;

    if( x->type != y->type )
        return x->type < y->type ? -1 : 1;
    return strcmp(x->name, y->name);
}

static void
organized_add(
    struct Organized* set,
    int type,
    const char* name,
    size_t len)
{
    if( set->count == set->capacity )
    {
        set->capacity = set->capacity ? set->capacity * 2 : 1024;
        set->names = realloc(set->names, (size_t)set->capacity * sizeof(*set->names));
        assert(set->names);
    }
    set->names[set->count].type = type;
    set->names[set->count].name = malloc(len + 1);
    assert(set->names[set->count].name);
    memcpy(set->names[set->count].name, name, len);
    set->names[set->count].name[len] = '\0';
    set->names[set->count].file = -1;
    set->names[set->count].block = -1;
    set->count++;
}

static const struct OrganizedName*
organized_find(
    const struct Organized* set,
    int type,
    const char* name)
{
    struct OrganizedName key;

    if( !set->count )
        return NULL;
    key.type = type;
    key.name = (char*)name;
    return bsearch(&key, set->names, (size_t)set->count, sizeof(key), organized_cmp);
}

static int
organized_has(
    const struct Organized* set,
    int type,
    const char* name)
{
    return organized_find(set, type, name) != NULL;
}

static void
organized_free(struct Organized* set)
{
    for( int i = 0; i < set->count; i++ )
        free(set->names[i].name);
    free(set->names);
    for( int i = 0; i < set->file_count; i++ )
        cp_config_file_free(&set->files[i]);
    free(set->files);
    memset(set, 0, sizeof(*set));
}

/* The cache's spelling of a value as a file holds it (cp_line_write's
 * line_escape): an unescaped `//` is written `/\/`, and each trailing space
 * `\ ` (a value that ends in spaces would otherwise lose them when the file
 * is read back; `val=5, - Mastered - ` is written `val=5, - Mastered -\ `). */
static void
value_as_written(
    const char* value,
    char* out,
    size_t out_size)
{
    size_t w = 0;
    size_t length = strlen(value);
    size_t trailing = 0;

    /* (a space the decoder already wrote escaped, `\ `, as a dbrow column's
     * text is, is not escaped twice) */
    while( trailing < length && value[length - 1 - trailing] == ' ' &&
           !(length - 1 - trailing > 0 && value[length - 2 - trailing] == '\\') )
        trailing++;
    for( size_t i = 0; value[i] && w + 3 < out_size; i++ )
    {
        if( value[i] == '/' && i > 0 && value[i - 1] == '/' )
            out[w++] = '\\';
        else if( value[i] == ' ' && i >= length - trailing )
            out[w++] = '\\';
        out[w++] = value[i];
    }
    out[w] = '\0';
}

/*
 * A home block of the revision against the cache's record: every client key
 * the cache states must be stated with the cache's value (a list, value for
 * value in order; a param, per param), and a client key the cache leaves
 * `default` must say `default`, unless the type's stored order rows make it
 * an ADDITIONAL field the client never encodes (cp_order_full_rows: a key or a
 * param the cache did not state is the server's alone). A field this
 * revision's client never reads (`server_section = own`) is the server's.
 * Each difference is one line naming the home's file:line. Returns how many.
 */
static int
value_check(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_Lines* cache,
    const struct CP_Config* home,
    const char* path)
{
    const struct CP_Type* type = cp_type(type_id);
    struct CP_MergeSet keys;
    int full = cp_order_full_rows(type_id);
    int errors = 0;

    memset(&keys, 0, sizeof(keys));
    keys.keys = type->keys;
    keys.fields = cp_ctx_fields(ctx, type_id);
    /* The cache's client keys, key by key, then the home's for each. */
    for( int i = 0; i < cache->count; i++ )
    {
        const char* line = cache->lines[i];
        const char* eq = strchr(line, '=');
        char key[128];
        int first = 1;

        if( !eq || (size_t)(eq - line) >= sizeof(key) )
            continue;
        snprintf(key, sizeof(key), "%.*s", (int)(eq - line), line);
        for( int j = 0; j < i && first; j++ )
            first = !(strncmp(cache->lines[j], key, strlen(key)) == 0 && cache->lines[j][strlen(key)] == '=');
        if( !first || strcmp(key, "param") == 0 || !cp_merge_client_key(&keys, key) )
            continue;
        {
            int c = 0, h = 0;
            int bad = 0;
            int at_line = 0;
            const char* home_value = "absent";
            char want[4096];

            want[0] = '\0';
            /* the cache's values for `key`, in order, against the home's */
            for( int j = i; j < cache->count; j++ )
            {
                const char* cv = cache->lines[j] + strlen(key) + 1;
                char spelled[32768]; /* a dbrow or enum text can run to several KB */

                if( !(strncmp(cache->lines[j], key, strlen(key)) == 0 && cache->lines[j][strlen(key)] == '=') )
                    continue;
                value_as_written(cv, spelled, sizeof(spelled));
                snprintf(want + strlen(want), sizeof(want) - strlen(want), "%s%s", c ? " | " : "", spelled);
                while( h < home->count && strcmp(home->lines[h].key, key) != 0 )
                    h++;
                if( h >= home->count )
                {
                    bad = 1;
                    break;
                }
                if( !at_line )
                    at_line = home->lines[h].line_no;
                if( strcmp(home->lines[h].value, spelled) != 0 &&
                    !(full && cp_value_is_default(spelled)) )
                {
                    bad = 1;
                    home_value = home->lines[h].value;
                    at_line = home->lines[h].line_no;
                }
                h++;
                c++;
            }
            for( ; !bad && h < home->count; h++ )
            {
                if( strcmp(home->lines[h].key, key) == 0 )
                {
                    bad = 1;
                    home_value = home->lines[h].value;
                    at_line = home->lines[h].line_no;
                }
            }
            if( bad )
            {
                fprintf(stderr, "%s:%d: %s [%s] %s=%s: the cache states %s\n", path, at_line, type->name,
                        home->debugname, key, home_value, want);
                errors++;
            }
        }
    }
    /* Params: each the cache stores, with its value; another only as an
     * additional field. */
    for( int i = 0; i < cache->count; i++ )
    {
        const char* line = cache->lines[i];
        char spelled[32768]; /* a dbrow or enum text can run to several KB */
        size_t n;
        int found = 0;

        if( strncmp(line, "param=", 6) != 0 || cp_value_is_default(line + 6) )
            continue;
        value_as_written(line + 6, spelled, sizeof(spelled));
        n = strcspn(spelled, ",");
        for( int h = 0; h < home->count && !found; h++ )
        {
            if( strcmp(home->lines[h].key, "param") != 0 || strncmp(home->lines[h].value, spelled, n) != 0 ||
                home->lines[h].value[n] != ',' )
                continue;
            found = 1;
            if( strcmp(home->lines[h].value, spelled) != 0 )
            {
                fprintf(stderr, "%s:%d: %s [%s] param=%s: the cache states param=%s\n", path,
                        home->lines[h].line_no, type->name, home->debugname, home->lines[h].value, spelled);
                errors++;
            }
        }
        if( !found )
        {
            fprintf(stderr, "%s:%d: %s [%s]: no param=%.*s: the cache states param=%s\n", path,
                    home->count ? home->lines[0].line_no : 0, type->name, home->debugname, (int)n, spelled,
                    spelled);
            errors++;
        }
    }
    if( !full )
    {
        for( int h = 0; h < home->count; h++ )
        {
            const char* hv = home->lines[h].value;
            size_t n = strcspn(hv, ",");
            int stored = 0;

            if( strcmp(home->lines[h].key, "param") != 0 || cp_value_is_default(hv) )
                continue;
            for( int i = 0; i < cache->count && !stored; i++ )
                stored = strncmp(cache->lines[i], "param=", 6) == 0 &&
                         strncmp(cache->lines[i] + 6, hv, n) == 0 && cache->lines[i][6 + n] == ',';
            if( !stored )
            {
                fprintf(stderr, "%s:%d: %s [%s] param=%s: the cache stores no such param\n", path,
                        home->lines[h].line_no, type->name, home->debugname, hv);
                errors++;
            }
        }
    }
    return errors;
}

static void
trim_line(char* line)
{
    size_t n = strlen(line);

    while( n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' ||
                 line[n - 1] == '\t') )
        line[--n] = '\0';
}

/** The records of one home file, as `type`'s: parsed whole, so its blocks
 *  can be held to the cache. */
static int
organized_read_records(
    struct Organized* set,
    int type,
    const char* path)
{
    struct CP_ConfigFile* f;

    set->files = realloc(set->files, (size_t)(set->file_count + 1) * sizeof(*set->files));
    assert(set->files);
    f = &set->files[set->file_count];
    memset(f, 0, sizeof(*f));
    if( !cp_config_file_load(f, path) )
    {
        fprintf(stderr, "cachepack: --organized lists %s, which does not load (above)\n", path);
        return 0;
    }
    set->file_count++;
    for( int b = 0; b < f->count; b++ )
    {
        organized_add(set, type, f->configs[b].debugname, strlen(f->configs[b].debugname));
        set->names[set->count - 1].file = set->file_count - 1;
        set->names[set->count - 1].block = b;
    }
    return 1;
}

/**
 * Every record a `<type>.packsources` file lists, except the dump itself.
 *
 * Lines are paths from the content root; `//`, `;` and `#` lines and blank lines
 * are comments. A listed file's type is its extension, so a name is left out of
 * its own type's dump only (`goblin` the npc and `goblin` the obj are two names).
 */
static int
organized_load(
    struct CP_Ctx* ctx,
    struct Organized* set,
    const char* list_path)
{
    FILE* in = fopen(list_path, "rb");
    char line[2048];
    char unpack_prefix[256];
    int ok = 1;

    if( !in )
    {
        fprintf(stderr, "cachepack: --organized %s: %s\n", list_path, strerror(errno));
        return 0;
    }
    cp_layout_dump_dir(unpack_prefix, sizeof(unpack_prefix), ctx->rev_name);
    while( ok && fgets(line, (int)sizeof(line), in) )
    {
        char* start = line;
        const char* dot;
        int type;
        char path[3200];

        trim_line(line);
        while( *start == ' ' || *start == '\t' )
            start++;
        if( !*start || start[0] == ';' || start[0] == '#' || (start[0] == '/' && start[1] == '/') )
            continue;
        if( strncmp(start, unpack_prefix, strlen(unpack_prefix)) == 0 )
            continue;
        dot = strrchr(start, '.');
        type = dot ? cp_type_by_name(dot + 1) : -1;
        if( type < 0 )
        {
            fprintf(stderr, "cachepack: --organized %s: `%s` is not a config record file\n",
                    list_path, start);
            ok = 0;
            break;
        }
        snprintf(path, sizeof(path), "%s/%s", ctx->srcdir, start);
        ok = organized_read_records(set, type, path);
    }
    fclose(in);
    return ok;
}

/* One output of the dump, written to `<path>.tmp` and moved into place at the
 * end, or not written at all (and a stale one deleted) when it says nothing. */
struct DumpFile
{
    char path[1400];
    char tmp_path[1500];
    FILE* out;
    int count;
};

static FILE*
dump_file_out(struct DumpFile* f)
{
    if( !f->out )
    {
        snprintf(f->tmp_path, sizeof(f->tmp_path), "%s.tmp", f->path);
        f->out = fopen(f->tmp_path, "wb");
        if( !f->out )
        {
            fprintf(stderr, "cachepack: cannot write %s: %s\n", f->tmp_path, strerror(errno));
            exit(1);
        }
    }
    f->count++;
    return f->out;
}

static int
dump_file_commit(struct DumpFile* f)
{
    if( f->out && fclose(f->out) != 0 )
    {
        fprintf(stderr, "cachepack: cannot write %s: %s\n", f->tmp_path, strerror(errno));
        return 0;
    }
    f->out = NULL;
    if( !f->count )
    {
        /* A stale file from an earlier run would say something this run did not. */
        if( remove(f->path) == 0 )
            printf("            removed stale %s\n", f->path);
        return 1;
    }
    remove(f->path); /* rename does not replace an existing file on Windows */
    if( rename(f->tmp_path, f->path) != 0 )
    {
        fprintf(stderr, "cachepack: cannot move %s to %s: %s\n", f->tmp_path, f->path,
                strerror(errno));
        return 0;
    }
    return 1;
}

/*
 * What a folder's dump was made from: `_unpack/.unpacked`, written by every
 * run that succeeds. Tool state, not a record (no pack list names it and no
 * build reads it), and nothing in it varies between two runs of the same
 * command: the revision, the cache's dat2 identity, and the previous
 * revision's name and identity (or `none` for a full dump).
 */
struct DumpOrigin
{
    char rev[64];
    char cache[64];
    char previous[160];
};

static int
cache_identity(
    const char* cache_dir,
    char* out,
    size_t out_size)
{
    char dat2[1300];
    uint32_t crc = 0;
    unsigned long long size = 0;

    snprintf(dat2, sizeof(dat2), "%s/main_file_cache.dat2", cache_dir);
    if( !file_digest(dat2, &crc, &size) )
    {
        fprintf(stderr, "cachepack: unpack: cannot read %s\n", dat2);
        return 0;
    }
    snprintf(out, out_size, "%llu %08x", size, crc);
    return 1;
}

static int
origin_read(
    const char* path,
    struct DumpOrigin* out)
{
    FILE* in = fopen(path, "rb");
    char line[512];

    memset(out, 0, sizeof(*out));
    if( !in )
        return 0;
    while( fgets(line, (int)sizeof(line), in) )
    {
        char* eq = strchr(line, '=');
        char* value;

        if( line[0] == '/' || !eq )
            continue;
        trim_line(line);
        value = eq + 1;
        while( *value == ' ' )
            value++;
        *eq = '\0';
        trim_line(line);
        if( strcmp(line, "rev") == 0 )
            snprintf(out->rev, sizeof(out->rev), "%s", value);
        else if( strcmp(line, "cache") == 0 )
            snprintf(out->cache, sizeof(out->cache), "%s", value);
        else if( strcmp(line, "previous") == 0 )
            snprintf(out->previous, sizeof(out->previous), "%s", value);
    }
    fclose(in);
    return 1;
}

static int
origin_write(
    const char* path,
    const struct DumpOrigin* origin)
{
    struct DumpFile f;

    memset(&f, 0, sizeof(f));
    snprintf(f.path, sizeof(f.path), "%s", path);
    fprintf(dump_file_out(&f),
            "// What this folder's dump was made from (cachepack unpack, docs/UNPACK.md).\n"
            "// Tool state, not a record: no pack list names it and no build reads it.\n"
            "rev = %s\ncache = %s\nprevious = %s\n",
            origin->rev, origin->cache, origin->previous);
    return dump_file_commit(&f);
}

/** Does `dump_dir` hold any dump file (`all.<type>`, `.merge`, `.removed`)? */
static int
dump_dir_has_dump(const char* dump_dir)
{
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        static const char* const suffix[] = { "", ".merge", ".removed" };

        for( int s = 0; s < 3; s++ )
        {
            char path[1400];
            struct stat st;

            snprintf(path, sizeof(path), "%s/all.%s%s", dump_dir, cp_type(t)->name, suffix[s]);
            if( stat(path, &st) == 0 )
                return 1;
        }
    }
    return 0;
}

/**
 * The runs that would lose or mix records, refused before anything is written
 * or deleted, each with one sentence:
 *
 *  (a) a comparison against the same cache (same bytes, whatever the path):
 *      nothing overrides it;
 *  (b) a folder whose dump was made from something else (another cache, another
 *      previous revision, a full dump where this is a comparison or the other
 *      way round), or a comparison into a folder holding a dump with no record
 *      of its origin: `--redump` replaces it on purpose;
 *  (c) a revision whose `pack/<rev>/<type>.packsources` names files outside
 *      `_unpack` (organized records) and no `--organized`: the dump would state
 *      those records a second time.
 */
static int
dump_allowed(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel,
    const struct CP_UnpackDumpOptions* opts,
    const char* dump_dir,
    struct DumpOrigin* origin)
{
    char marker[1400];
    struct DumpOrigin had;

    memset(origin, 0, sizeof(*origin));
    snprintf(origin->rev, sizeof(origin->rev), "%s", ctx->rev_name);
    if( !cache_identity(ctx->cache_dir, origin->cache, sizeof(origin->cache)) )
        return 0;
    if( opts->previous_rev )
    {
        char previous[64];

        assert(opts->previous_dir);
        if( !cache_identity(opts->previous_dir, previous, sizeof(previous)) )
            return 0;
        if( strcmp(previous, origin->cache) == 0 )
        {
            fprintf(stderr,
                    "cachepack: unpack: refused: %s is the same cache as %s (dat2 %s); a "
                    "revision is compared against the revision it is introduced over, never "
                    "itself\n",
                    opts->previous_dir, ctx->cache_dir, origin->cache);
            return 0;
        }
        snprintf(origin->previous, sizeof(origin->previous), "%s %s", opts->previous_rev,
                 previous);
    }
    else
        snprintf(origin->previous, sizeof(origin->previous), "none");

    snprintf(marker, sizeof(marker), "%s/.unpacked", dump_dir);
    if( !opts->redump )
    {
        if( origin_read(marker, &had) )
        {
            if( strcmp(had.rev, origin->rev) != 0 || strcmp(had.cache, origin->cache) != 0 ||
                strcmp(had.previous, origin->previous) != 0 )
            {
                fprintf(stderr,
                        "cachepack: unpack: refused: %s holds the dump of %s from cache %s "
                        "against previous %s, and this run is %s from cache %s against "
                        "previous %s; pass --redump to replace it\n",
                        dump_dir, had.rev, had.cache, had.previous, origin->rev, origin->cache,
                        origin->previous);
                return 0;
            }
        }
        else if( opts->previous_rev && dump_dir_has_dump(dump_dir) )
        {
            fprintf(stderr,
                    "cachepack: unpack: refused: %s holds a dump with no record of what it was "
                    "made from (no .unpacked), and a comparison would replace or delete it; "
                    "pass --redump to replace it\n",
                    dump_dir);
            return 0;
        }
    }

    if( opts->organized_count == 0 )
    {
        char pack_dir[1100];
        char prefix[256];

        cp_tree_dir(pack_dir, sizeof(pack_dir), ctx->srcdir, "pack");
        cp_layout_dump_dir(prefix, sizeof(prefix), ctx->rev_name);
        for( int t = 0; t < CP_TYPE_COUNT; t++ )
        {
            char path[1300];
            char line[2048];
            FILE* in;

            if( !sel->all && !(sel->mask & (1u << t)) )
                continue;
            snprintf(path, sizeof(path), "%s/%s.packsources", pack_dir, cp_type(t)->name);
            in = fopen(path, "rb");
            if( !in )
                continue;
            while( fgets(line, (int)sizeof(line), in) )
            {
                char* start = line;

                trim_line(line);
                while( *start == ' ' || *start == '\t' )
                    start++;
                if( !*start || start[0] == ';' || start[0] == '#' ||
                    (start[0] == '/' && start[1] == '/') )
                    continue;
                if( strncmp(start, prefix, strlen(prefix)) == 0 )
                    continue;
                fprintf(stderr,
                        "cachepack: unpack: refused: %s names records outside _unpack (%s); "
                        "pass it as --organized so they are not dumped a second time\n",
                        path, start);
                fclose(in);
                return 0;
            }
            fclose(in);
        }
    }
    return 1;
}

static int
dump_type(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const char* dump_dir,
    const struct Organized* organized,
    const struct LC_Pack* prev_table)
{
    const struct CP_Type* type = cp_type(type_id);
    struct CP_Group group;
    struct CP_Group old_group;
    int have = cp_group_open(ctx, type_id, &group);
    int have_old = 0;
    struct DumpFile all, merge, removed, order;
    struct CP_Lines lines, old_lines;
    struct CP_OrderStats order_stats;
    uint8_t* order_buffer = NULL;
    int organized_out = 0;
    int ok = 1;

    memset(&old_group, 0, sizeof(old_group));
    memset(&all, 0, sizeof(all));
    memset(&merge, 0, sizeof(merge));
    memset(&removed, 0, sizeof(removed));
    memset(&order, 0, sizeof(order));
    memset(&order_stats, 0, sizeof(order_stats));
    snprintf(all.path, sizeof(all.path), "%s/all.%s", dump_dir, type->name);
    snprintf(merge.path, sizeof(merge.path), "%s/all.%s.merge", dump_dir, type->name);
    snprintf(removed.path, sizeof(removed.path), "%s/all.%s.removed", dump_dir, type->name);
    if( ctx->compare_open )
        have_old = cp_group_open_disk(ctx, &ctx->compare, type_id, &old_group);
    cp_lines_init(&lines);
    cp_lines_init(&old_lines);

    /* The stored opcode order of every record, beside the id table
     * (cp_order_path), computed exactly as the old unpack does. */
    if( have && cp_order_type_has(ctx, type_id) && !(type->flags & CP_TYPE_NO_ENCODER) )
    {
        cp_order_path(ctx, type->name, order.path, sizeof(order.path));
        {
            char dir[1400];

            snprintf(dir, sizeof(dir), "%s", order.path);
            *strrchr(dir, '/') = '\0';
            ensure_dir_p(dir);
        }
        order_header(dump_file_out(&order), type_id);
        order_buffer = malloc(64 * 1024);
        assert(order_buffer);
    }

    for( int i = 0; have && i < group.count; i++ )
    {
        int id = group.ids ? group.ids[i] : i;
        int size = 0;
        const uint8_t* record = cp_group_record(&group, i, &size);
        const char* name;
        int old_index;

        if( !record )
            continue;
        if( !dump_lines(ctx, type_id, id, record, size, &lines) )
        {
            fprintf(stderr, "cachepack: %s %d failed to unpack\n", type->name, id);
            ok = 0;
            continue;
        }
        name = cp_name_ensure(ctx, type_id, id);
        if( order_buffer )
        {
            uint32_t packed = order_pack_text(ctx, type_id, id, name, record, size, order_buffer);

            if( packed == 0 )
            {
                fprintf(stderr, "cachepack: %s %d: its text does not pack\n", type->name, id);
                order_stats.failed++;
            }
            else
                cp_order_unpack_record(ctx, type_id, id, record, size, order_buffer, (int)packed,
                                       order.out, &order_stats);
        }

        old_index = have_old ? cp_group_find_id(&old_group, id) : -1;
        if( old_index < 0 )
        {
            /* New in this cache (in a full dump every record is). */
            {
                const struct OrganizedName* home = organized_find(organized, type_id, name);

                if( home )
                {
                    /* Held to the cache: a home block's client key that says
                     * something else is an error naming its file:line. */
                    if( home->file >= 0 )
                    {
                        struct CP_Lines client;
                        struct Organized* set = (struct Organized*)organized;
                        const struct CP_ConfigFile* f = &set->files[home->file];

                        cp_lines_init(&client);
                        if( type->unpack(ctx, id, record, size, &client) )
                            set->value_errors += value_check(ctx, type_id, &client,
                                                             &f->configs[home->block], f->path);
                        cp_lines_free(&client);
                    }
                    organized_out++;
                    continue;
                }
            }
            cp_lines_write(&lines, name, dump_file_out(&all));
            continue;
        }

        int old_size = 0;
        const uint8_t* old_record = cp_group_record(&old_group, old_index, &old_size);
        struct RSCache profile = ctx->profile;
        int decoded;

        /* The old bytes in the old revision's codec; the names are this
         * revision's, so two blocks differ only where the records do. */
        ctx->profile = ctx->compare_profile;
        decoded = old_record && dump_lines(ctx, type_id, id, old_record, old_size, &old_lines);
        ctx->profile = profile;
        if( !decoded )
        {
            fprintf(stderr, "cachepack: %s %d: the previous cache's record failed to unpack\n",
                    type->name, id);
            ok = 0;
            continue;
        }
        if( lines_equal(&lines, &old_lines) )
            continue;
        FILE* out = dump_file_out(&merge);
        fprintf(out, "// --------\n");
        cp_lines_write(&lines, name, out);
        cp_lines_write(&old_lines, name, out);
    }

    /* What the previous cache held and this one does not, by the name the
     * previous revision gave it. */
    for( int i = 0; have_old && i < old_group.count; i++ )
    {
        int id = old_group.ids ? old_group.ids[i] : i;
        const char* name;

        if( have && cp_group_find_id(&group, id) >= 0 )
            continue;
        name = prev_table ? lc_pack_name(prev_table, id) : NULL;
        if( !name )
            name = cp_name_get(ctx, type_id, id);
        if( name )
            fprintf(dump_file_out(&removed), "%d=%s\n", id, name);
        else
            fprintf(dump_file_out(&removed), "%d=%s_%d\n", id, type->name, id);
    }

    cp_lines_free(&lines);
    cp_lines_free(&old_lines);
    free(order_buffer);
    if( order_stats.failed )
        ok = 0;
    if( !dump_file_commit(&all) || !dump_file_commit(&merge) || !dump_file_commit(&removed) )
        ok = 0;
    if( order.path[0] && (!ok || !dump_file_commit(&order)) )
    {
        if( order.out )
            fclose(order.out);
        ok = 0;
    }

    if( !have && !have_old )
        printf("  %-11s absent\n", type->name);
    else
    {
        printf("  %-11s %6d records:", type->name, have ? group.count : 0);
        if( ctx->compare_open )
            printf(" %d new, %d changed, %d removed", all.count, merge.count, removed.count);
        else
            printf(" %d dumped", all.count);
        if( organized_out )
            printf(", %d organized elsewhere", organized_out);
        if( order.path[0] )
            printf("; %d in stored order", order_stats.records);
        printf("\n");
    }
    if( have )
        cp_group_free(&group);
    if( have_old )
        cp_group_free(&old_group);
    return ok;
}

/** Which ids a table names, so names added this run can be told from the
 *  names it already had. */
static unsigned char*
table_snapshot(const struct LC_Pack* pack)
{
    unsigned char* had = calloc((size_t)(pack->max > 0 ? pack->max : 1), 1);

    assert(had);
    LC_PACK_FOR_EACH(pack, id)
    {
        if( lc_pack_name(pack, id) )
            had[id] = 1;
    }
    return had;
}

/**
 * The revision's own component names, over the cache's.
 *
 * A value naming an interface component (an enum's `val=0,combat_interface:...`)
 * is spelled from the names table like every other reference. For components
 * that table is each interface's `interfaces/<file>.compack`, where the tree may
 * name a child the cache leaves numeric (`style_slot_0` for `0`); the dump uses
 * the table's name, as it does the id table's for a record. A revision with no
 * compack for an interface keeps the cache's names.
 */
static void
tree_component_names(struct CP_Ctx* ctx)
{
    const struct LC_Pack* ifaces = &ctx->names.asset_packs[CP_ASSET_INTERFACE];
    int named = 0;

    LC_PACK_FOR_EACH(ifaces, iface)
    {
        const char* iface_name = lc_pack_name(ifaces, iface);
        const char* file = cp_asset_file(ctx, CP_ASSET_INTERFACE, iface);
        struct LC_Pack children;
        char path[1400];

        if( !iface_name || !file )
            continue;
        snprintf(path, sizeof(path), "%s/interfaces/%s.compack", ctx->srcdir, file);
        if( !lc_pack_load(&children, path, "com", 1) )
            continue;
        LC_PACK_FOR_EACH(&children, child)
        {
            const char* child_name = lc_pack_name(&children, child);
            const char* had = lc_pack_name(&ctx->names.components, (iface << 16) | child);
            char full[600];

            if( !child_name || child > 0xFFFF )
                continue;
            snprintf(full, sizeof(full), "%s:%s", iface_name, child_name);
            if( had && strcmp(had, full) == 0 )
                continue;
            lc_pack_set(&ctx->names.components, (iface << 16) | child, full);
            named++;
        }
        lc_pack_free(&children);
    }
    if( named )
        printf("  %-11s %6d component names from the revision's interfaces/<name>.compack\n",
               "component", named);
}

int
cp_unpack_dump_run(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel,
    const struct CP_UnpackDumpOptions* opts)
{
    char dump_dir[1200];
    struct Organized organized;
    unsigned char* had[CP_TYPE_COUNT];
    int had_max[CP_TYPE_COUNT];
    int carried[CP_TYPE_COUNT];
    struct LC_Pack prev_tables[CP_TYPE_COUNT];
    struct DumpOrigin origin;
    int ok = 1;

    assert(ctx);
    assert(sel);
    assert(opts);
    assert(ctx->cache_open);
    memset(&organized, 0, sizeof(organized));
    memset(carried, 0, sizeof(carried));
    memset(prev_tables, 0, sizeof(prev_tables));

    {
        char rel[256];

        cp_layout_dump_dir(rel, sizeof(rel), ctx->rev_name);
        rel[strlen(rel) - 1] = '\0'; /* the folder, without its `/` */
        snprintf(dump_dir, sizeof(dump_dir), "%s/%s", ctx->srcdir, rel);
    }
    /* Everything that can refuse, before anything is written or deleted. */
    if( !dump_allowed(ctx, sel, opts, dump_dir, &origin) )
        return 0;
    for( int i = 0; i < opts->organized_count; i++ )
    {
        if( !organized_load(ctx, &organized, opts->organized[i]) )
        {
            organized_free(&organized);
            return 0;
        }
    }
    if( organized.count )
        qsort(organized.names, (size_t)organized.count, sizeof(*organized.names), organized_cmp);
    if( ensure_dir_p(dump_dir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", dump_dir);
        organized_free(&organized);
        return 0;
    }

    /*
     * The previous revision's tables: the names of what the new cache removed,
     * and the start of a revision that has no table yet, whose records carried
     * over keep their names (LostCity keeps one table for the world). Only ids
     * the new cache holds are carried.
     */
    for( int t = 0; t < CP_TYPE_COUNT && opts->previous_rev; t++ )
    {
        struct LC_Pack* pack = &ctx->names.packs[t];
        struct LC_Pack* prev = &prev_tables[t];
        struct CP_Group group;
        char path[1200];

        assert(opts->previous_world);
        snprintf(path, sizeof(path), "%s/%s.pack", opts->previous_world, cp_type(t)->name);
        /* The previous revision's table, its pins (a bare line is a server-only
         * name of that revision's, no record of any cache). */
        memset(prev, 0, sizeof(*prev));
        snprintf(prev->type, sizeof(prev->type), "%s", cp_type(t)->name);
        {
            struct stat st;
            struct RSCache_NameIds ids;
            char err[1600];

            if( stat(path, &st) == 0 )
            {
                if( !RSCache_NameIdsLoadTable(path, cp_type(t)->name, &ids, err, (int)sizeof(err)) )
                {
                    fprintf(stderr, "cachepack: %s\n", err);
                    organized_free(&organized);
                    return 0;
                }
                for( int r = 0; r < ids.count; r++ )
                {
                    if( ids.rows[r].pinned )
                        lc_pack_set(prev, (int)ids.rows[r].id, ids.rows[r].name);
                }
                RSCache_NameIdsFree(&ids);
            }
        }
        if( pack->count > 0 || prev->count <= 0 || !cp_group_open(ctx, t, &group) )
            continue;
        LC_PACK_FOR_EACH(prev, id)
        {
            const char* name = lc_pack_name(prev, id);

            if( name && cp_group_find_id(&group, id) >= 0 )
            {
                lc_pack_set(pack, id, name);
                carried[t]++;
            }
        }
        cp_group_free(&group);
        if( carried[t] )
            printf("  %-11s %6d names carried from %s's table\n", cp_type(t)->name, carried[t],
                   opts->previous_rev);
    }

    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        had[t] = table_snapshot(&ctx->names.packs[t]);
        had_max[t] = ctx->names.packs[t].max;
    }
    printf("Seeding names from the cache's gameval table...\n");
    cp_names_seed_from_cache(ctx);
    tree_component_names(ctx);

    printf("Dumping %s's config records into %s\n", ctx->rev_name, dump_dir);
    if( ctx->compare_open )
        printf("  against the previous revision %s: new records only, .merge for changed ones\n",
               opts->previous_rev);
    for( int t = 0; t < CP_TYPE_COUNT && ok; t++ )
    {
        if( !sel->all && !(sel->mask & (1u << t)) )
            continue;
        ok = dump_type(ctx, t, dump_dir, &organized, opts->previous_rev ? &prev_tables[t] : NULL);
    }
    if( organized.value_errors )
    {
        fprintf(stderr, "cachepack: unpack: %ld client key(s) of the organized homes differ from the "
                        "cache (above): a labelled revision's records are the cache's\n",
                organized.value_errors);
        ok = 0;
    }
    organized_free(&organized);
    /* What the revision's own build checks its client against (cp_organize.h). */
    if( ok && !opts->previous_rev )
        ok = cp_client_crcs_write(ctx);

    /*
     * The id tables gain the names the dump used for ids they lacked. A name for
     * an id the cache does not hold (a value naming a record that is not there)
     * is not written: the table lists records, and that one has none.
     */
    for( int t = 0; t < CP_TYPE_COUNT && ok; t++ )
    {
        struct LC_Pack* pack = &ctx->names.packs[t];
        struct CP_Group group;
        int have = cp_group_open(ctx, t, &group);
        int added = 0;
        int* drop = NULL;
        int drop_count = 0;
        char path[1200];
        char dir[1200];

        LC_PACK_FOR_EACH(pack, id)
        {
            if( id < had_max[t] && had[t][id] )
                continue;
            if( have && cp_group_find_id(&group, id) >= 0 )
            {
                added++;
                continue;
            }
            drop = realloc(drop, (size_t)(drop_count + 1) * sizeof(int));
            assert(drop);
            drop[drop_count++] = id;
        }
        for( int i = 0; i < drop_count; i++ )
            lc_pack_remove(pack, drop[i]);
        free(drop);
        if( have )
            cp_group_free(&group);
        if( drop_count )
            printf("  %-11s %6d ids named by a record but absent from the cache: no table line\n",
                   cp_type(t)->name, drop_count);
        if( !added && !carried[t] )
            continue;
        cp_config_member_index(path, sizeof(path), ctx->srcdir, cp_type(t)->name);
        snprintf(dir, sizeof(dir), "%s", path);
        *strrchr(dir, '/') = '\0';
        ensure_dir_p(dir);
        if( !cp_id_table_save(pack, path, ctx->rev_name, NULL) )
            ok = 0;
        else
            printf("  %-11s %6d names added -> %s\n", cp_type(t)->name, added + carried[t], path);
    }
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        free(had[t]);
        lc_pack_free(&prev_tables[t]);
    }

    if( ok )
    {
        char marker[1400];

        snprintf(marker, sizeof(marker), "%s/.unpacked", dump_dir);
        ok = origin_write(marker, &origin);
    }
    if( ok )
    {
        /* The same statement where git keeps it: the dump folder is the
         * cache's raw dump, which the content repository does not track
         * (docs/UNPACK.md), so what the revision was unpacked from is also
         * written to pack/<rev>/unpack.origin. */
        char pack_rev[1100];
        char tracked[1300];

        /* (the unpacked revision's folder, not the tree's own: a new
         * revision is unpacked into a tree whose meta.ini names the previous) */
        snprintf(pack_rev, sizeof(pack_rev), "%s/pack/%s", ctx->srcdir, ctx->rev_name);
        ok = ensure_dir_p(pack_rev) == 0;
        if( !ok )
            fprintf(stderr, "cachepack: unpack: cannot create %s\n", pack_rev);
        else
        {
            snprintf(tracked, sizeof(tracked), "%s/unpack.origin", pack_rev);
            ok = origin_write(tracked, &origin);
        }
    }
    printf("%s. %d short decodes, %d unresolved names.\n", ok ? "Done" : "FAILED",
           ctx->warn_short_decode, ctx->warn_unresolved_name);
    return ok;
}

int
cp_check_base_identity(const char* srcdir, const char* base_dir)
{
    assert(srcdir);
    assert(base_dir);
    char meta[1300];
    cp_tree_meta(meta, sizeof(meta), srcdir);
    FILE* file = fopen(meta, "r");
    if( !file )
        return 1; /* a tree with no meta.ini states no source to hold a base to */

    unsigned long long want_size = 0;
    unsigned int want_crc = 0;
    int have_size = 0, have_crc = 0, in_source = 0;
    char line[512];
    while( fgets(line, (int)sizeof(line), file) )
    {
        if( line[0] == '[' )
        {
            in_source = strncmp(line, "[source]", 8) == 0;
            continue;
        }
        if( !in_source )
            continue;
        if( sscanf(line, "dat2_size = %llu", &want_size) == 1 )
            have_size = 1;
        else if( sscanf(line, "dat2_crc32 = %x", &want_crc) == 1 )
            have_crc = 1;
    }
    fclose(file);
    if( !have_size || !have_crc )
        return 1;

    char dat2[1300];
    uint32_t crc = 0;
    unsigned long long size = 0;
    snprintf(dat2, sizeof(dat2), "%s/main_file_cache.dat2", base_dir);
    if( !file_digest(dat2, &crc, &size) )
    {
        fprintf(stderr, "cachepack: cannot read %s to check it is the tree's source cache\n", dat2);
        return 0;
    }
    if( size != want_size || crc != want_crc )
    {
        fprintf(stderr,
                "cachepack: --base %s is not the cache this tree was unpacked from\n"
                "cachepack:   %s/meta.ini [source]: dat2 %llu bytes, crc32 %08x\n"
                "cachepack:   %s: dat2 %llu bytes, crc32 %08x\n"
                "cachepack: every record the tree does not restate would keep the other "
                "build's bytes — a cache of two builds at once\n",
                base_dir, srcdir, want_size, want_crc, dat2, size, crc);
        return 0;
    }
    return 1;
}

void
cp_layout_dump_dir(
    char* out,
    size_t size,
    const char* rev)
{
    char dir[256];
    int n;

    assert(out);
    RSCache_TreeUnpackDir(rev, dir, sizeof(dir));
    n = snprintf(out, size, "%s/", dir);
    assert(n > 0);
    assert((size_t)n < size);
}

void
cp_layout_dump_file(
    char* out,
    size_t size,
    const char* rev,
    const char* type)
{
    char dir[256];
    int n;

    assert(out);
    assert(type);
    cp_layout_dump_dir(dir, sizeof(dir), rev);
    n = snprintf(out, size, "%sall.%s", dir, type);
    assert(n > 0);
    assert((size_t)n < size);
}

int
cp_layout_home_split(
    const char* home,
    const char* rev,
    char* folder,
    size_t folder_size,
    char* file,
    size_t file_size)
{
    const char* worlds[1];
    char world[256];

    assert(home);
    assert(rev);
    worlds[0] = rev;
    if( RSCache_TreeIsDump(home) )
        return 0;
    return RSCache_TreeSplit(home, worlds, 1, folder, folder_size, world, sizeof(world), file, file_size) ? 1 : 0;
}
