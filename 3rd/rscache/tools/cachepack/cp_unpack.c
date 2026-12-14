#include <assert.h>
#include "cachepack.h"
#include "cp_order.h"
#include "cp_text.h"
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
 *   - always rewrite `configs/osrs243/all.<type>` from the *new* cache (tree matches bytes)
 *   - when `--compare` is set, also write under `configs/_unpack/<rev_name>/`:
 *       all.<type>         ids present only in the new cache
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
        printf("            %6d stale pack names -> configs/_unpack/%s/stale.%s.pack\n", stale,
               ctx->rev_name[0] ? ctx->rev_name : "?", type->name);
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

    char path[1400];
    char configs_dir[1100];
    cp_tree_dir(configs_dir, sizeof(configs_dir), ctx->srcdir, "configs");
    snprintf(path, sizeof(path), "%s/all.%s", configs_dir, type->name);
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
    char unpack_dir[1200];
    unpack_dir[0] = '\0';
    if( have_compare && ctx->rev_name[0] )
    {
        snprintf(unpack_dir, sizeof(unpack_dir), "%s/configs/_unpack/%s", ctx->srcdir,
                 ctx->rev_name);
        if( ensure_dir_p(unpack_dir) != 0 )
        {
            fprintf(stderr, "cachepack: cannot create %s\n", unpack_dir);
            fclose(out);
            cp_group_free(&group);
            cp_group_free(&compare_group);
            return 0;
        }
    }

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
        fprintf(order_out,
                "// The stored opcode order of each %s record whose cache bytes are not what\n"
                "// pack writes from configs/all.%s, by id. Grammar: cp_order.h.\n\n",
                type->name, type->name);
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
                snprintf(path, sizeof(path), "%s/all.%s", unpack_dir, type->name);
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

    printf("  %-11s %6d records -> %s\n", type->name, written, path + strlen(ctx->srcdir) + 1);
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
        if( n_new )
            printf("            %6d new ids     -> configs/_unpack/%s/all.%s\n", n_new,
                   ctx->rev_name, type->name);
        if( n_merge )
            printf("            %6d changed     -> configs/_unpack/%s/all.%s.merge\n", n_merge,
                   ctx->rev_name, type->name);
        report_stale_names(ctx, type_id, &group, unpack_dir[0] ? unpack_dir : NULL);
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
     * treated as derived (docs/CONTENT_PACK_PLAN.md §0). That only pays off if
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
    /* The records folder, configs/<rev>/ (cp_tree_dir), two levels below srcdir. */
    cp_tree_dir(dir, sizeof(dir), ctx->srcdir, "configs");
    if( ensure_dir_p(dir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", dir);
        return 0;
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
        printf("Comparing against previous cache; deltas -> configs/_unpack/%s/\n",
               ctx->rev_name[0] ? ctx->rev_name : "?");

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
        printf("Review configs/_unpack/%s/ before absorbing server overlays for the new rev.\n",
               ctx->rev_name[0] ? ctx->rev_name : "?");
    return 1;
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
