#include "cachepack.h"
#include "cp_order.h"
#include "cp_incremental.h"

#include "checksum.h"
#include "cp_fields.h"
#include "cp_membership.h"
#include "cp_merge.h"
#include "cp_organize.h"
#include "cp_prevbuild.h"
#include "cp_records.h"
#include "cp_register.h"
#include "cp_walk.h"
#include "tool_posix_compat.h"

#include "archive.h"
#include "cache_edit.h"
#include "cache_write.h"
#include "dat2disk.h"

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#if defined(_WIN32)
#include <direct.h>
#define cp_mkdir(p) _mkdir(p)
#else
#include <unistd.h>
#define cp_mkdir(p) mkdir(p, 0755)
#endif

/*
 * The pack driver — LostCity's engine/tools/pack/config/PackShared.ts `packConfigs`.
 *
 * The reference reads every `.npc` / `.loc` / ... under the source tree, parses each
 * `[name]` block, packs it into a `.dat`/`.idx` pair, and finally writes the whole
 * config jagfile into the cache. Same shape here, with the container of the era:
 * one archive per type inside config table 2, one file per record id, written
 * through RSCache_Dat2Edit so the reference table's CRCs, sizes and child lists all
 * move with it.
 *
 * ## Why this writes into a copy of a cache rather than building one from nothing
 *
 * A cache is far more than its configs — models, sprites, maps, scripts, sounds and
 * a dozen other tables that this tool leaves alone. Emitting only the config table
 * would produce a directory the client cannot boot. So `pack` starts from a base
 * cache, exactly as the reference's `cache.write(0, 2, config)` writes one archive
 * into an existing cache file and leaves the rest untouched. Use `--base` to copy
 * first; without it the cache at `--out` is edited in place.
 *
 * ## Ordering
 *
 * Types are packed in register order, and the register puts the referenced types
 * first, because a `.loc` naming a sequence needs that sequence's pack line loaded.
 * Pack lines all load up front, so the order only matters for reporting.
 */

struct RSCache_EntryKinds*
cp_entry_kinds(struct CP_Ctx* ctx)
{
    assert(ctx);
    if( !ctx->entry_kinds )
        ctx->entry_kinds = RSCache_EntryKindsNew();
    return ctx->entry_kinds;
}

int
cp_walk_content(struct CP_Ctx* ctx)
{
    char listdir[1200];
    char configs[1200];
    char revision_root[1300];
    char why[1400];
    size_t root_length;
    const char* rev;

    assert(ctx);
    /* The tree's revision's lists (pack/<rev>/<type>.packsources and the
     * constants script.packsources names): exactly the files a build of the
     * revision reads (cp_rev_open's cp_walk_listed). Nothing is walked: a
     * folder or extension scan never decides what is packed. */
    cp_tree_dir(listdir, sizeof(listdir), ctx->srcdir, "pack");
    cp_tree_dir(configs, sizeof(configs), ctx->srcdir, "configs");
    root_length = strlen(ctx->srcdir);
    assert(strncmp(configs, ctx->srcdir, root_length) == 0 && configs[root_length] == '/');
    rev = strrchr(configs, '/') + 1;
    if( !cp_walk_listed(&ctx->walk, ctx->srcdir, listdir, configs + root_length + 1, why, sizeof(why)) )
    {
        fprintf(stderr, "cachepack: the tree's lists (%s): %s\n", listdir, why);
        return 0;
    }
    snprintf(revision_root, sizeof(revision_root), "%s/server/scripts/%s", ctx->srcdir, rev);
    cp_merge_organized_set(ctx->walk.organized_mask, revision_root);
    return 1;
}

int
cp_server_stamp_write(
    struct CP_Ctx* ctx,
    const char* server_dir)
{
    struct RSCache_ServerPackStamp stamp;

    assert(ctx);
    assert(server_dir);
    memset(&stamp, 0, sizeof(stamp));
    stamp.fingerprint = RSCache_ServerPackFingerprint(ctx->srcdir);
    stamp.writer = ctx->writer;
    if( RSCache_ServerPackStampWrite(server_dir, &stamp) )
        return 1;
    fprintf(stderr, "cachepack: cannot write %s/stamp.txt\n", server_dir);
    return 0;
}

/** Is the pack at `server_dir` already what this run would write? */
/* cp_membership_path under the tree's names folder (cp_tree_dir): a revision
 * sharing a tree keeps its membership beside its own pack files. */
static void
tree_membership_path(
    char* out,
    size_t out_size,
    const char* srcdir,
    const char* ns,
    enum CP_MembershipSide side)
{
    char dir[1100];

    cp_tree_dir(dir, sizeof(dir), srcdir, "pack");
    cp_membership_path(out, out_size, dir, ns, side);
}

static int
server_pack_fresh(
    struct CP_Ctx* ctx,
    const char* server_dir)
{
    struct RSCache_ServerPackStamp stamp;

    if( ctx->force_server || !RSCache_ServerPackStampRead(server_dir, &stamp) )
        return 0;
    if( stamp.writer != ctx->writer )
        return 0;
    return stamp.fingerprint == RSCache_ServerPackFingerprint(ctx->srcdir);
}

void
cp_server_dir(
    const struct CP_Ctx* ctx,
    char* out,
    size_t out_size)
{
    assert(ctx);
    assert(out);
    if( ctx->server_out[0] )
        snprintf(out, out_size, "%s", ctx->server_out);
    else
        snprintf(out, out_size, "%s/server/pack", ctx->srcdir);
}

/** Names are the id authority: a `[name]` with no pack line has no id to write to. */
static int
resolve_id(
    struct CP_Ctx* ctx,
    enum CP_TypeId type,
    const char* debugname,
    int* out_id)
{
    int id = cp_name_find(ctx, type, debugname);
    if( id >= 0 )
    {
        *out_id = id;
        return 1;
    }
    fprintf(
        stderr,
        "cachepack: %s [%s] has no id — add a line to the world's id table, pack/<world>/%s.pack\n",
        cp_type(type)->name,
        debugname,
        cp_type(type)->name);
    return 0;
}

struct CP_PackStats
{
    int records;
    int bytes;
    int failed;
    /** The server pack's own counters — see the section below. */
    int server_records;
    int server_fields;
    int server_bytes;
    /**
     * §2's cells (a) and (c) — an entity carrying a field its side cannot
     * receive, and an entity nothing claims.
     *
     * Separate from `failed`, which counts records that could not be *written*.
     * These were written, or deliberately were not; what is wrong is the tree's
     * statement about them. Both reach the exit status, because a routing error
     * that only printed would be the silence this whole change removes.
     */
    int membership_errors;
    /** Client encodings written into the server pack (`pack_server_records`). */
    int server_client_records;
    int server_client_bytes;
    /** `client = pure <root>...`: the world's records on the pure client, and
     *  how many of the export's they replaced whole. */
    int world_records;
    int world_replaced;
};

/* The real path of the folder holding `path`. */
static int
dir_real(
    const char* path,
    char* out)
{
    char dir[PATH_MAX];
    const char* slash = strrchr(path, '/');

    if( !slash )
        return 0;
    snprintf(dir, sizeof(dir), "%.*s", (int)(slash - path), path);
    return realpath(dir, out) != NULL;
}

static int
ck_compare(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static void
ck_push(
    char*** list,
    int* count,
    const char* entry)
{
    *list = realloc(*list, (size_t)(*count + 1) * sizeof(**list));
    assert(*list);
    (*list)[*count] = strdup(entry);
    assert((*list)[*count]);
    (*count)++;
}

/*
 * A server section states server keys only (docs/PACK_REVCONFIG.md, "Server
 * records: one record, two sections"): a key the client reads in a later
 * root is refused unless `[sources] client_keys` lists it as debt the owner
 * has not ruled on, and a listed one whose value is now the cache's is
 * refused too (the line and the entry go). A `param` line is keyed
 * `param:<name>` and checked only where the cache's copy of the record states
 * that param with another value: a param the cache copy lacks (the server's
 * own, or a Jagex param the server adds) never reaches the client, and an
 * equal one changes nothing. A world's own client folder states client
 * sections and is not checked.
 */
/* The cache's value and a server section's, compared as the client would
 * read them. `category` is the one key the export spells as an id
 * (`category=684`) and an authored section as a name (`door_closed`):
 * text-equal would call a restated category different. */
static int
client_value_equal(
    struct CP_Ctx* ctx,
    const char* key,
    const char* cache,
    const char* value)
{
    int a;
    int b;

    if( strcmp(cache, value) == 0 )
        return 1;
    /* `default` is "no category", not a name: one side stating none and the
     * other one is a difference, never a lookup. */
    if( strcmp(key, "category") != 0 || cp_value_is_default(cache) || cp_value_is_default(value) )
        return 0;
    return cp_resolve_category(ctx, cache, &a) && cp_resolve_category(ctx, value, &b) &&
           a == b;
}

static int
client_keys_check(
    struct CP_Ctx* ctx,
    const char* type,
    const struct CP_MergeSet* merged,
    const struct CP_ConfigFile* layer,
    const char* path)
{
    char dir[PATH_MAX];
    int ok = 1;

    if( !ctx->client_keys_on && !ctx->client_keys_write[0] )
        return 1;
    if( dir_real(path, dir) )
    {
        for( int r = 0; r < ctx->client_root_count; r++ )
        {
            char root[PATH_MAX];

            char marker[PATH_MAX + 16];
            struct stat st;

            if( realpath(ctx->client_roots[r], root) && strcmp(root, dir) == 0 &&
                (snprintf(marker, sizeof(marker), "%s/.revision", root), stat(marker, &st) == 0) )
                return 1;
        }
    }
    for( int b = 0; b < layer->count; b++ )
    {
        const struct CP_Config* block = &layer->configs[b];
        const struct CP_MergedRecord* rec = cp_merge_find(merged, block->debugname);

        /* Only a record the cache holds has a client half to disagree with: a
         * record only the tree has is the server's whole (a server-only
         * dbrow, enum or param) and states what it likes. */
        if( !rec || rec->origin_rank != 0 )
            continue;
        for( int l = 0; l < block->count; l++ )
        {
            const char* key = block->lines[l].key;
            const char* value = block->lines[l].value;
            const char* cache = NULL;
            char entry[512];
            char* const* found = NULL;
            enum CP_ClientKeyVerdict verdict;
            int adds = 0;
            int param_line = 0;

            if( strcmp(key, "param") == 0 )
            {
                /* A param is keyed by its name, not by `param`. Only a VALUE the
                 * cache's own copy states differently is a client disagreement:
                 * a param the cache copy lacks (a server param, or a Jagex param
                 * the server adds) never reaches the client, and a restated
                 * equal value (a generated combat block) changes nothing. */
                const char* comma = strchr(value, ',');
                size_t name_len = comma ? (size_t)(comma - value) : strlen(value);

                for( int k = 0; k < rec->count; k++ )
                {
                    const char* cv = rec->lines[k].value;

                    if( rec->lines[k].rank == 0 && strcmp(rec->lines[k].key, "param") == 0 &&
                        strncmp(cv, value, name_len) == 0 && cv[name_len] == ',' )
                    {
                        cache = cv;
                        break;
                    }
                }
                if( !cache || strcmp(cache, value) == 0 )
                    continue;
                param_line = 1;
                snprintf(entry, sizeof(entry), "%s param:%.*s %s", type, (int)name_len, value,
                         block->debugname);
            }
            else
            {
                if( !cp_merge_client_key(merged, key) )
                    continue;
                for( int k = 0; k < rec->count; k++ )
                {
                    if( rec->lines[k].rank == 0 && strcmp(rec->lines[k].key, key) == 0 )
                    {
                        cache = rec->lines[k].value;
                        break;
                    }
                }
                snprintf(entry, sizeof(entry), "%s %s %s", type, key, block->debugname);
            }
            {
                const struct RSCache_RegisterField* field =
                    param_line || !merged->fields ? NULL
                                                  : RSCache_RegisterFindLine(merged->fields, key);
                int cache_states = cache && !cp_value_is_default(cache);
                int equal = cache ? client_value_equal(ctx, key, cache, value)
                                  : cp_value_is_default(value);

                verdict = param_line ? CP_CLIENT_KEY_DIFFERS
                                     : cp_client_key_verdict(field, cache_states, equal);
                adds = field && field->server_section == RSCACHE_REGISTER_SERVER_SECTION_ADDS;
                /* A key the cache does not state, on a type whose full order
                 * rows say what the cache stated (cp_order_full_rows): the
                 * server's alone, never encoded on the revision's client
                 * (pure_revision_view). An ADDITIONAL field, not a
                 * contradiction. */
                if( !param_line && !cache_states && cp_order_full_rows_named(type) )
                    verdict = CP_CLIENT_KEY_ACCEPT;
            }
            if( verdict == CP_CLIENT_KEY_ACCEPT )
                continue;
            if( ctx->client_keys_write[0] )
            {
                char line[1600];

                if( verdict == CP_CLIENT_KEY_REDUNDANT )
                {
                    snprintf(line, sizeof(line), "%s\t%s", entry, path);
                    ck_push(&ctx->ck_equal, &ctx->ck_equal_count, line);
                }
                else
                {
                    snprintf(line, sizeof(line), "%s = %s", entry, cache ? cache : "default");
                    ck_push(&ctx->ck_found, &ctx->ck_found_count, line);
                }
                continue;
            }
            {
                const char* want = entry;

                found = bsearch(&want, ctx->client_keys, (size_t)ctx->client_key_count,
                                sizeof(*ctx->client_keys), ck_compare);
            }
            if( found )
            {
                const char* declared = ctx->client_key_values[found - ctx->client_keys];

                ctx->client_key_hits[found - ctx->client_keys] = 1;
                cp_records_note_hit(block->debugname, *found);
                /* The parked entry carries the cache's value, which the pure
                 * client encodes: it must be the cache's. */
                if( !client_value_equal(ctx, key, cache ? cache : "default", declared) )
                {
                    fprintf(stderr,
                            "cachepack: %s: `%s = %s`: the cache's copy of the record says `%s`\n",
                            ctx->client_keys_path, entry, declared, cache ? cache : "default");
                    ok = 0;
                }
            }
            if( verdict == CP_CLIENT_KEY_REDUNDANT )
            {
                fprintf(stderr,
                        "cachepack: %s [%s]: `%s=%s` is the cache's own value: delete the "
                        "line%s%s%s\n",
                        path, block->debugname, key, value, found ? " and its entry `" : "",
                        found ? entry : "", found ? "` in the client-keys list" : "");
                ok = 0;
            }
            else if( !found )
            {
                fprintf(stderr,
                        "cachepack: %s [%s]: `%s=%s` disagrees with the cache's copy of the "
                        "record (%s): the server agrees with the cache on a key the client "
                        "reads%s. Fix the content (delete the line, or bind what needs it to "
                        "the cache's value); %s does not list it, and only shrinks\n",
                        path, block->debugname, key, value, cache ? cache : "none",
                        adds ? ", and may only add one where the cache states none" : "",
                        ctx->client_keys_path);
                ok = 0;
            }
        }
    }
    return ok;
}

/* ---- the server pack ----------------------------------------------------- */

/*
 * `server/pack/` — the half of a record the client cache cannot hold.
 *
 * A cache npc record says what the client needs and nothing about hitpoints,
 * respawn rate or hunt mode, because no client opcode exists for them. Until now
 * those reached the server by being re-parsed out of the `.npc` files under
 * `server/scripts` at every boot, which is the "two tools write a derived cache
 * and they do not compose" problem of `docs/CONTENT_ARCHITECTURE.md` §3.5.
 *
 * So `pack` now emits both halves from the *same* merged record: the client band
 * into the target cache, and the server band into a second dat2 under the content
 * tree. `src/torirsserver/torirs_server_servercodec.c` reads that band back; the opcodes and
 * widths on both sides come from `fields/<type>.ini` and from nowhere else.
 *
 * ## Addressed as (config kind, record id)
 *
 * One archive per record, in the idx numbered by the type's config kind — the same
 * two coordinates the client cache uses, so a server record is found by the same
 * arithmetic as the client one it overlays. There is no reference table: nothing
 * needs to enumerate the pack, and `RSCache_Dat2DiskWriteArchive` writes none. The
 * per-archive header (`cp_fields.h`) carries the version and CRC that a reference
 * table would otherwise have supplied.
 *
 * ## Rebuilt whole, never appended to
 *
 * The container appends and orphans: an archive rewritten in place leaves its old
 * sectors behind, and a record *deleted* from the tree keeps its old archive
 * forever. Both are wrong for an output that is purely derived, so the dat2 and
 * its idx files are removed before the run. That is also why a `--types` run
 * produces a partial server pack, which is said out loud rather than left to be
 * discovered.
 */

/** mkdir -p, for the two components under srcdir. */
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

static int
ensure_dir_p(const char* path)
{
    char buf[1200];
    size_t len;

    snprintf(buf, sizeof(buf), "%s", path);
    len = strlen(buf);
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
 * Clear the server pack so the run rebuilds it from nothing.
 *
 * Targeted rather than a recursive delete: the `.dat2` and the idx of every config
 * kind this tool knows, and nothing else. A tree may keep other things under
 * `server/`, and a packer that removes a directory it did not create is a packer
 * that eventually removes the wrong one.
 */
static void
server_pack_clear(const char* dir)
{
    char path[1200];
    int group_count = 0;
    const struct CP_ServerGroup* groups = cp_server_groups(&group_count);

    /* The write path keeps the .dat2 and .idxN open between archives. Windows
     * will not delete a file that still has an open handle, so a stale cached
     * handle here would turn "rebuild the server pack from nothing" into
     * "append to yesterday's" — silently, because remove() just fails. */
    RSCache_Dat2DiskWriteFlush();

    /* The stamp first: an interrupted rebuild must leave a pack the server
     * refuses, never yesterday's stamp over half of today's archives. */
    snprintf(path, sizeof(path), "%s/stamp.txt", dir);
    remove(path);
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    remove(path);
    for( int i = 0; i < CP_TYPE_COUNT; i++ )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, cp_type(i)->config_kind);
        remove(path);
        /* Its client-record group too, or a stale idx is left indexing into the
         * dat2 just removed. */
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir,
                 RSCache_ServerPackRecordsGroup(cp_type(i)->config_kind));
        remove(path);
    }
    snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, RSCACHE_SERVERPACK_DEFAULTS_GROUP);
    remove(path);
    snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir,
             RSCACHE_SERVERPACK_CLIENT_IDS_GROUP);
    remove(path);
    for( int i = 0; i < group_count; i++ )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, groups[i].group);
        remove(path);
    }
}

/** Per-register-field tallies, so an unresolved value is reported once per field
 *  rather than once per record — 800 door locs would otherwise print 800 lines.
 *
 *  `unresolved` and `no_ref` used to be one counter with one message, and the
 *  message described only `no_ref` ("the register declares no `ref` namespace
 *  for it"). A field that *did* declare a `ref` and named something the pack has
 *  never heard of therefore printed a line blaming the register, was dropped
 *  from the band, read back as *absent*, and got answered with the declared
 *  default — a second silent default one layer below the first. They are two
 *  different facts and only one of them is a declared gap. */
struct CP_FieldTally
{
    int written;
    int unresolved;
    int no_ref;
    int out_of_range;
    char sample[64];
    char no_ref_sample[64];
};

/** The `param=<name>,<value>` line for `name` on `rec`, as its value, or NULL. */
static const char*
param_line_value(
    const struct CP_MergedRecord* rec,
    const char* name,
    char* scratch,
    size_t scratch_size)
{
    size_t n = strlen(name);

    for( int i = 0; i < rec->count; i++ )
    {
        const char* value = rec->lines[i].value;

        if( strcmp(rec->lines[i].key, "param") != 0 && strcmp(rec->lines[i].key, CP_KEY_SERVER_PARAM) != 0 )
            continue;
        if( strncmp(value, name, n) != 0 || value[n] != ',' )
            continue;
        snprintf(scratch, scratch_size, "%s", value + n + 1);
        return scratch;
    }
    return NULL;
}

/** The `<name>=<value>` line for `name` on `rec`, or NULL. */
static const char*
key_line_value(
    const struct CP_MergedRecord* rec,
    const char* name)
{
    for( int i = 0; i < rec->count; i++ )
    {
        if( strcmp(rec->lines[i].key, name) == 0 )
            return rec->lines[i].value;
    }
    return NULL;
}

/**
 * The text stating `field` on `rec`, or NULL when the record does not state it.
 *
 * One spelling per field, the one `fields/<type>.ini` declares (`text = key` or
 * `text = param`), exactly as a client key has one spelling. `hitpoints=default`
 * is the record saying it does not state the field, the same marker a client key
 * uses (cp_text.h). The other spelling is not a second way to say the same thing:
 * fields_spelling_check refuses it before anything is packed.
 */
static const char*
merged_value(
    const struct CP_MergedRecord* rec,
    const struct RSCache_RegisterField* field,
    char* scratch,
    size_t scratch_size)
{
    const char* value;

    if( field->text == RSCACHE_REGISTER_TEXT_PARAM )
        value = param_line_value(rec, field->name, scratch, scratch_size);
    else
    {
        value = key_line_value(rec, field->name);
        if( value )
        {
            snprintf(scratch, scratch_size, "%s", value);
            value = scratch;
        }
    }
    if( !value )
        return NULL;
    /* As the server reads a line: `hitpoints=350   // [wiki]` states 350. */
    cp_value_clean(scratch);
    if( cp_value_is_default(value) )
        return NULL;
    return value;
}

/**
 * Refuse a field stated in the spelling its register does not declare. Returns
 * the number of such lines on `rec` (each reported).
 */
static int
fields_spelling_check(
    struct CP_Ctx* ctx,
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec)
{
    int wrong = 0;

    for( int f = 0; f < fields->count; f++ )
    {
        const struct RSCache_RegisterField* field = &fields->entries[f];
        char scratch[512];
        const char* other = field->text == RSCACHE_REGISTER_TEXT_PARAM
                                ? key_line_value(rec, field->name)
                                : param_line_value(rec, field->name, scratch, sizeof(scratch));

        if( !other || field->client == RSCACHE_REGISTER_CLIENT_NATIVE )
            continue;
        /* A `param=<name>,...` line where a real param is called `<name>` is that
         * param (obj's cache param 436 is `levelrequire`; the server's own
         * requirement list is the key `levelrequire<N>=`), not this field
         * misspelled. */
        if( field->text != RSCACHE_REGISTER_TEXT_PARAM &&
            cp_name_find(ctx, CP_TYPE_PARAM, field->name) >= 0 )
            continue;
        fprintf(stderr,
                "cachepack: %s [%s]: `%s` is spelled as a %s here, and fields/%s.ini declares "
                "`text = %s` — one spelling per field\n",
                fields->type, rec->debugname, field->name,
                field->text == RSCACHE_REGISTER_TEXT_PARAM ? "key" : "param", fields->type,
                field->text == RSCACHE_REGISTER_TEXT_PARAM ? "param" : "key");
        wrong++;
    }
    return wrong;
}

static int record_is_defaults_block(const struct CP_MergedRecord* rec);

/**
 * The whole-record key check over every merged record, client and server keys,
 * plus the one-spelling rule. Reports every failure; returns 0 if there was one.
 */
static int
merged_records_check(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_MergeSet* merged)
{
    const struct CP_Type* type = cp_type(type_id);
    const struct RSCache_Register* fields = cp_ctx_fields(ctx, type_id);
    struct CP_ConfigLine* lines = NULL;
    int capacity = 0;
    int failed = 0;

    for( int r = 0; r < merged->count; r++ )
    {
        const struct CP_MergedRecord* rec = &merged->records[r];
        struct CP_Config view;

        if( rec->count > capacity )
        {
            capacity = rec->count * 2;
            lines = realloc(lines, (size_t)capacity * sizeof(*lines));
            assert(lines);
        }
        for( int i = 0; i < rec->count; i++ )
        {
            lines[i].key = rec->lines[i].key;
            lines[i].value = rec->lines[i].value;
            lines[i].line_no = 0;
        }
        memset(&view, 0, sizeof(view));
        view.debugname = rec->debugname;
        view.lines = lines;
        view.count = rec->count;
        /* Every record states every key (rank 0 already did, so this is what
         * catches a new record). `[default]` is not a record: it states what a
         * record is before any block describes it, so only the keys it sets
         * mean anything. */
        if( !record_is_defaults_block(rec) &&
            !cp_keys_check_config_full(ctx, type, fields, &view, rec->debugname) )
            failed++;
        if( fields_spelling_check(ctx, fields, rec) )
            failed++;
    }
    free(lines);
    if( failed )
        fprintf(stderr, "cachepack: %s: %d record(s) refused — see above\n", type->name, failed);
    return failed == 0;
}


/**
 * A decimal literal, or a name in the namespace the register declares.
 *
 * `cp_resolve_ref` is deliberately not used: it warns per call site, and here the
 * interesting report is per field over the whole type. A field with no `ref` and a
 * symbolic value is not an error — `huntmode = aggressive` is an engine enum with
 * no cache namespace — it is a declared gap, and the tally is how it stays visible.
 *
 * Three answers, not two:
 *
 *   1   resolved (a literal, or a name the `ref` namespace holds)
 *   0   the field declares a `ref` and the name is not in it — an error: the
 *       author named something that does not exist and the value would vanish
 *  -1   the field declares no `ref` at all, so nothing could have resolved it —
 *       the declared gap
 */
static int
resolve_field_value(
    struct CP_Ctx* ctx,
    const struct RSCache_RegisterField* field,
    const char* text,
    int* out)
{
    int ref_type;
    int id;

    if( cp_parse_int(text, out) )
        return 1;
    if( !field->ref[0] )
        return -1;
    /* LostCity's lookupParamValue: `null` is the stated absence for any
     * ref-typed value and packs as -1 — `param=death_drop,null` is "drops
     * nothing", not a name that failed to resolve. Only meaningful for fields
     * whose wire width can carry it, which the u4 range check enforces. */
    if( strcmp(text, "null") == 0 )
    {
        *out = -1;
        return 1;
    }
    /* A misspelled `ref` is already fatal at the top of pack_server_type, so a
     * type that does not resolve here cannot happen — treat it as the gap rather
     * than blaming the author for the register's typo. */
    ref_type = cp_type_by_name(field->ref);
    if( ref_type < 0 )
        return -1;
    id = cp_name_find(ctx, (enum CP_TypeId)ref_type, text);
    if( id < 0 )
        return 0;
    *out = id;
    return 1;
}

/**
 * Is this block the type's `[default]`, rather than a record?
 *
 * `[default]` states what a record is *before* any block describes it. It has no
 * id by construction, the server reads it from the text overlay (the tree's
 * `general/configs/npc_default.npc`), and no encoder writes it anywhere. Counting
 * it as an unresolved name meant the one legitimate no-id block sat permanently
 * in the same bucket as a genuine typo, which is why that bucket could never be
 * made fatal.
 *
 * Named, because four places have to agree about it and one of them got it
 * wrong: the seeder wrote `default` into `pack/npc.server`, where it is a claim
 * that an entity with that name has a server half — and there is no such entity,
 * so `ToriRSServer_Pack`'s id check reported the name as unresolvable. That is the
 * check doing its job; the fix is that a defaults block is not a membership
 * candidate at all. The spelling stays in one function so a second type's
 * defaults block cannot be handled by three of the four.
 *
 * The fourth caller is the routing gate itself. A block no membership file names
 * and no cache holds is §2's cell (c) and an error, which `[default]` would be
 * permanently — it is not an entity, so nothing can ever claim it.
 */
static int
record_is_defaults_block(const struct CP_MergedRecord* rec)
{
    return strcmp(rec->debugname, "default") == 0;
}

/** Note one value of `field` that could not go, keeping the first as a sample. */
static void
tally_refuse(
    struct CP_FieldTally* tally,
    int no_ref,
    const char* text)
{
    if( no_ref )
    {
        if( !tally->no_ref )
            snprintf(tally->no_ref_sample, sizeof(tally->no_ref_sample), "%s", text);
        tally->no_ref++;
        return;
    }
    if( !tally->unresolved )
        snprintf(tally->sample, sizeof(tally->sample), "%s", text);
    tally->unresolved++;
}

/**
 * One scalar int field's text to its number. 1 and `*out` set; 0 when the text
 * is not a value of the field; -1 when the register gives no way to read a
 * non-number (no `values`, `type` or `ref`).
 *
 * In order: a word the field's `values = ...` row declares (`huntmode=aggressive`),
 * then its single `type` as a db column reads it (`boolean`, `coord`, `obj`), then
 * a number or a `ref` name.
 */
static int
band_scalar_value(
    struct CP_Ctx* ctx,
    const struct RSCache_RegisterField* field,
    const char* text,
    int* out)
{
    if( RSCache_RegisterWordValue(field, text, out) )
        return 1;
    /* `^dks_attackrate`: a constant, read as the field's type reads its text. */
    if( text[0] == '^' )
    {
        const struct CP_ValueType* type =
            field->type_count == 1 ? cp_value_type_named(field->types[0]) : NULL;

        if( type && type->spell == CP_VALUE_STRING )
            type = NULL;
        return cp_value_int_read(ctx, type, text, out);
    }
    if( field->type_count == 1 )
    {
        const struct CP_ValueType* type = cp_value_type_named(field->types[0]);

        if( !type || type->spell == CP_VALUE_STRING )
            return -1;
        return cp_value_int_read(ctx, type, text, out);
    }
    if( !field->ref[0] && field->word_count == 0 && !cp_parse_int(text, out) )
        return -1;
    return resolve_field_value(ctx, field, text, out);
}

/** The number after `field`'s stem in `key` (`stock12` -> 12), or -1 when `key`
 *  is not one of the field's numbered lines. */
static int
band_indexed_number(
    const struct RSCache_RegisterField* field,
    const char* key)
{
    size_t stem = strlen(field->name);
    long number;
    char* end;

    if( strncmp(field->name, key, stem) != 0 || key[stem] < '0' || key[stem] > '9' )
        return -1;
    number = strtol(key + stem, &end, 10);
    if( *end || number < 0 || number > 65535 )
        return -1;
    return (int)number;
}

/**
 * Read one tuple's text into `tuple`, `field->type_count` elements by the field's
 * `type`s. Returns 1, or 0 with the failing text in `tally`.
 *
 * A string element points into `buffer`, which is the CALLER's: it has to
 * outlive this call until RSCache_BandRecordAppendTuple has copied the tuple.
 * It used to be a local here, and every string band value was copied out of a
 * dead stack frame — correct only while nothing reused the frame in between
 * (AddressSanitizer: stack-use-after-scope).
 */
static int
band_tuple(
    struct CP_Ctx* ctx,
    const struct RSCache_RegisterField* field,
    const char* text,
    struct RSCache_BandValue* tuple,
    struct CP_FieldTally* tally,
    char* buffer,
    size_t buffer_size)
{
    char* parts[RSCACHE_REGISTER_TYPES_MAX];
    int found;

    assert(buffer);
    if( strlen(text) >= buffer_size )
    {
        tally_refuse(tally, 0, text);
        return 0;
    }
    snprintf(buffer, buffer_size, "%s", text);
    found = cp_value_split(buffer, field->type_count, parts);
    if( found != field->type_count )
    {
        tally_refuse(tally, 0, text);
        return 0;
    }
    for( int e = 0; e < field->type_count; e++ )
    {
        const struct CP_ValueType* type = cp_value_type_named(field->types[e]);

        tuple[e].i = 0;
        tuple[e].s = NULL;
        if( !type )
        {
            tally_refuse(tally, 1, field->types[e]);
            return 0;
        }
        if( type->spell == CP_VALUE_STRING )
            tuple[e].s = parts[e];
        else if( !cp_value_int_read(ctx, type, parts[e], &tuple[e].i) )
        {
            tally_refuse(tally, 0, parts[e]);
            return 0;
        }
    }
    /* AppendTuple copies the strings, so pointers into the caller's `buffer`
     * are enough as long as it is still in scope there. */
    return 1;
}

/** One line of a list field, and where it sorts. */
struct BandListLine
{
    int number;
    const char* key;
    const char* value;
};

static int
band_list_line_order(
    const void* a,
    const void* b)
{
    const struct BandListLine* x = a;
    const struct BandListLine* y = b;

    return x->number < y->number ? -1 : x->number > y->number;
}

/**
 * State list field `f` from `rec`'s lines. Returns 1 when the record states the
 * list (even with no tuples: `stock=empty`), 0 when it does not, and -1 when a
 * tuple was refused — a list with a hole is not written short, and the record's
 * band goes unwritten rather than wrong.
 *
 * `text = indexed`: `stock1=...`, `stock2=...` in the order of their numbers,
 * which must not repeat; markers on the bare stem. `text = list`: every
 * `<name>=...` line in file order, markers on the same key.
 */
static int
band_list(
    struct CP_Ctx* ctx,
    const struct RSCache_RegisterField* field,
    int f,
    const struct CP_MergedRecord* rec,
    struct CP_FieldTally* tally,
    struct RSCache_BandRecord* record)
{
    struct BandListLine* lines;
    int count = 0;
    int markers = 0;
    int empty = 0;
    int result = 1;

    lines = malloc((size_t)(rec->count + 1) * sizeof(*lines));
    assert(lines);
    for( int i = 0; i < rec->count; i++ )
    {
        const char* key = rec->lines[i].key;
        const char* value = rec->lines[i].value;
        int number = -1;

        if( strcmp(key, field->name) == 0 &&
            (cp_value_is_default(value) || cp_value_is_empty(value)) )
        {
            markers++;
            empty += cp_value_is_empty(value);
            continue;
        }
        if( field->text == RSCACHE_REGISTER_TEXT_PARAM )
        {
            /* `param=levelrequire,attack,60`: the tuple is what follows the name. */
            size_t n = strlen(field->name);

            if( strcmp(key, "param") != 0 || strncmp(value, field->name, n) != 0 ||
                value[n] != ',' )
                continue;
            value += n + 1;
            if( cp_value_is_default(value) || cp_value_is_empty(value) )
            {
                markers++;
                empty += cp_value_is_empty(value);
                continue;
            }
            number = count;
        }
        else if( field->text == RSCACHE_REGISTER_TEXT_LIST )
        {
            if( strcmp(key, field->name) != 0 )
                continue;
            number = count;
        }
        else
        {
            number = band_indexed_number(field, key);
            if( number < 0 )
                continue;
        }
        lines[count].number = number;
        lines[count].key = key;
        lines[count].value = value;
        count++;
    }

    if( markers && count )
    {
        /* The merge drops a lower layer's marker when a higher one lists, so a
         * marker beside entries is one layer saying both. */
        tally_refuse(tally, 0, "a marker beside entries");
        result = -1;
    }
    else if( !count )
    {
        result = empty ? 1 : 0;
        if( empty )
            RSCache_BandRecordAppendTuple(record, f, NULL, 0);
    }
    else
    {
        qsort(lines, (size_t)count, sizeof(*lines), band_list_line_order);
        for( int i = 0; i < count && result > 0; i++ )
        {
            struct RSCache_BandValue tuple[RSCACHE_REGISTER_TYPES_MAX];
            char text[2048];

            /* `stock3` twice in one layer: which one is meant? */
            if( i > 0 && lines[i].number == lines[i - 1].number )
            {
                tally_refuse(tally, 0, lines[i].key);
                result = -1;
            }
            else if( !band_tuple(ctx, field, lines[i].value, tuple, tally, text, sizeof(text)) )
                result = -1;
            else
                RSCache_BandRecordAppendTuple(record, f, tuple, field->type_count);
        }
    }
    free(lines);
    return result;
}

/** How many of `record`'s stated band fields are the server's alone -- not a
 *  mirror of a native client field. What membership's "server half" counts. */
static int
band_server_only_fields(
    const struct RSCache_Register* fields,
    const struct RSCache_BandRecord* record)
{
    int count = 0;

    for( int f = 0; f < fields->band_count; f++ )
        count += RSCache_PresenceHas(&record->present, f) &&
                 fields->entries[f].client != RSCACHE_REGISTER_CLIENT_NATIVE;
    return count;
}

/**
 * Fill `record` with the band fields `rec` states, tallying every value that
 * could not go. Returns how many fields landed — the record's presence count —
 * or -1 when a list field was refused part-way (the record is then unusable).
 *
 * Lifted out of `pack_server_type` so the membership seeder can ask the same
 * question the writer asks (`cp_membership_emit`). "Does this record have a
 * server half" is exactly `stated != 0`, and a seeder that re-derived it from
 * the register would be a second answer to a question with one gate — which is
 * the class of drift this whole change exists to remove. Nothing here writes, so
 * the caller decides what the answer is for.
 */
static int
server_band_build(
    struct CP_Ctx* ctx,
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec,
    struct CP_FieldTally* tally,
    struct RSCache_BandRecord* record)
{
    int stated = 0;

    RSCache_BandRecordReset(record);
    /* `entries[0, band_count)` are the band fields, so `f` is also the field's
     * index in the band record (RSCache_BandIndex). */
    for( int f = 0; f < fields->band_count; f++ )
    {
        const struct RSCache_RegisterField* field = &fields->entries[f];
        char scratch[512];
        const char* text;
        int value = 0;

        if( field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            int listed = band_list(ctx, field, f, rec, &tally[f], record);

            if( listed < 0 )
            {
                RSCache_BandRecordFree(record);
                return -1;
            }
            if( listed )
            {
                stated++;
                tally[f].written++;
            }
            continue;
        }

        /*
         * Presence is the criterion — never a comparison against a default,
         * and above all never against zero. `death_drop` defaults to -1 and obj
         * 0 is a real obj; the reader keeps "absent" and "present and zero"
         * apart precisely so the authored record can say either. The writer's
         * job is to preserve that distinction, and it has no defaults record to
         * derive it from anyway.
         */
        text = merged_value(rec, field, scratch, sizeof(scratch));
        if( !text )
            continue;
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING )
        {
            RSCache_BandRecordSetString(record, f, cp_value_is_empty(text) ? "" : text);
            stated++;
            tally[f].written++;
            continue;
        }
        /* `hitpoints=empty` is a list's marker on a key that holds one value. */
        if( cp_value_is_empty(text) )
        {
            tally_refuse(&tally[f], 0, text);
            continue;
        }
        {
            int resolved = band_scalar_value(ctx, field, text, &value);

            if( resolved <= 0 )
            {
                tally_refuse(&tally[f], resolved < 0, text);
                continue;
            }
        }
        /*
         * Range-checked before it is stated, and refused rather than masked: a
         * truncated id is a valid id for some other record. `u1`/`u2` read back
         * zero-extended, so only `u4` carries a negative — which is exactly what
         * `death_drop`'s -1 needs. The encoder asserts on a value that does not
         * fit, so this is the only place a bad value is a diagnostic.
         */
        if( !RSCache_BandFits(fields, f, value) )
        {
            if( !tally[f].out_of_range )
                snprintf(tally[f].sample, sizeof(tally[f].sample), "%d", value);
            tally[f].out_of_range++;
            continue;
        }
        RSCache_BandRecordSet(record, f, value);
        stated++;
        tally[f].written++;
    }
    return stated;
}

/* ---- the entity gate ------------------------------------------------------ */

/*
 * Which entities have a half on each side — docs/PACK_ENTITY_SPLIT_PLAN.md §4
 * step 3, *enforce*.
 *
 * The field register (`fields/<type>.ini`) says which **fields** reach which
 * side. `pack/<rev>/<ns>.client` and `pack/<rev>/<ns>.server` say which **entities** do, and
 * until this step nothing read them: the packer asked *where a `[name]` block was
 * authored* — provenance — and consulted one boolean per type. Provenance leaves
 * no artifact a second tool can disagree with, which is the defect the split
 * exists to remove.
 *
 * ## The rule, per side
 *
 *   client   named in `pack/<rev>/<ns>.client`, **or** the base cache already holds
 *            (config kind, id).
 *   server   named in `pack/<rev>/<ns>.server`.
 *
 * The second client clause is CONTENT_PACK_PLAN §0's substrate rule stated as a
 * lookup, and it is what lets `<ns>.client` be a *subset* rather than a roster:
 * restating every cache record would be 143,435 lines that have to agree with
 * `configs/<rev>/all.<ns>.compack` by hand (§8.2). It is a genuine second source and
 * not provenance renamed — the answer comes from the cache this pack is building
 * on, which is open anyway, rather than from which directory a block was found
 * in. The two are held against each other here and the disagreements are counted:
 * a rank-0 record the cache does not hold, and a rank-1-only record it does, are
 * both reported per type.
 *
 * ## The two files overlap; they do not partition
 *
 * "In the server pack" means *has a server half*, not *is exclusively ours*. An
 * npc is a cache record on the client and twenty server fields in the band at the
 * same time, so `npc.server` naming 2,199 records takes none of them off the
 * client — the substrate clause answers that question independently.
 *
 * ## The three cells §2 refuses to leave as fallthrough
 *
 *   (a) a client-only entity carrying a server field   ERROR
 *   (b) a server-only entity carrying a client field   counted, never fatal
 *   (c) an entity in neither file                      ERROR, naming both files
 *
 * (b) is not (a) mirrored. The 32 authored enums are server tables wearing enum
 * grammar and every field they state is client-shaped; erroring would make the
 * gate permanently red and teach nobody anything. It is counted and named.
 *
 * (a) is asked as *states a band field, and `<ns>.server` does not name it*.
 * "Client-only" would need the substrate clause, and `pack --server-only` opens
 * no cache — a server gate that answered differently in the two modes would break
 * the one property that mode has, that its bands are the bands a full pack
 * writes. The shipped condition covers (a) exactly and additionally catches an
 * unclaimed record, which the client pass names as (c).
 *
 * (c) is scoped by the substrate clause — *in neither file **and** not in the
 * base cache* — because a cache record is claimed by the cache and the files
 * deliberately do not restate it. Without that scope the error would fire on
 * every record in every namespace that has no membership file, which §8.3 says
 * means the opposite: everything there is the cache's.
 *
 * ## What is left of `records = client|server`
 *
 * The **default**, and only that: it routes a record named in neither file, which
 * is what keeps the migration incremental. A namespace nobody has seeded still
 * packs exactly as it did, and the same is true per record inside a seeded
 * namespace. Where a record *is* named, the file is the whole answer.
 *
 * The server side's incremental switch is the file's *existence* rather than a
 * per-record default: there is no `records =` for the band — the old gate is
 * field presence — so "unnamed record, no `<ns>.server` on disk" keeps the band
 * gate, while "unnamed record, `<ns>.server` on disk" writes no band and errors
 * if the record states one. That is what makes deleting a line from the file
 * actually move the record, which is step 4's whole feature.
 */

/**
 * The gate the packer used before membership existed, now the **default** for a
 * record no membership file names.
 *
 * A record no cache layer states is *new*, and new records are opt-in.
 * `records = client` in the type's register is the opt-in. Without it a block
 * that exists only under `server/scripts` is taken for a server table wearing a
 * config type's grammar, which is what the authored enums are: `bank_tabs` and
 * `worn_slots` are read by `ToriRSServer_ContentEnum` and no client script has ever
 * heard of them. Writing them would add records with no reader.
 *
 * It reads `origin_rank`, so it is provenance — which is exactly why it is no
 * longer the answer. It survives as the fallback because a tree whose membership
 * has not been seeded must still pack the way it packed yesterday.
 */
static int
record_is_client(
    const struct CP_MergedRecord* rec,
    const struct RSCache_Register* fields)
{
    return !(rec->origin_rank > 0 && !fields->records_client);
}

/**
 * One namespace's routing evidence: the two files, and the base cache's id set.
 *
 * Built once per type and handed to both halves of the pack, so the client loop
 * and the band writer answer the same question from the same bytes. `base` is
 * open only when a cache is (`pack --server-only` opens none), and `base_open`
 * says so rather than leaving "not in the cache" to stand in for "did not look".
 */
struct CP_Routing
{
    struct CP_Membership client;
    struct CP_Membership server;
    struct CP_Group base;
    int base_open;

    /* client-side populations */
    int client_by_name;
    int client_by_substrate;
    int client_by_rank0;
    int client_by_default;
    int cell_b;      /**< server-only entities that state a client field */
    int server_only; /**< records the client side refused, cell (b) or not */
    /* server-side populations */
    int server_by_name;
    int server_by_alloc; /**< claimed by pack/<rev>/<ns>.alloc — the allocation is the membership */
    int band_by_alloc;   /**< the same clause, asked by the band gate */
    int server_by_default;
    /* errors */
    int cell_a;
    int cell_c;
    /* the substrate clause held against provenance — §8.2 asks for both */
    int rank0_not_in_cache;
    int rank0_nameless;
    int rank1_in_cache;
};

static void
routing_load(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    struct CP_Routing* routing)
{
    const struct CP_Type* type = cp_type(type_id);
    char path[1200];

    memset(routing, 0, sizeof(*routing));
    /* No membership files (docs/PACK_REVCONFIG.md, phase 6): a record of ours
     * a client cache holds is pinned in pack/<rev>/<ns>.names (`client_ours`), and
     * a band is written for a record that states a server field. The two
     * sets stay empty, `present` 0. */
    cp_membership_init(&routing->client, type->name, CP_MEMBERSHIP_CLIENT);
    cp_membership_init(&routing->server, type->name, CP_MEMBERSHIP_SERVER);
    (void)path;

    /*
     * The substrate clause needs the cache's own id set, so it is read from the
     * cache and not from the tree. A group that will not open leaves the clause
     * *unanswered* rather than answering "no": every cache record would otherwise
     * look unclaimed at once, and the gate would drop the namespace.
     */
    if( ctx->cache_open && type->config_kind >= 0 )
        routing->base_open = cp_group_open(ctx, type_id, &routing->base);
}

static void
routing_free(struct CP_Routing* routing)
{
    if( routing->base_open )
        cp_group_free(&routing->base);
    cp_membership_free(&routing->client);
    cp_membership_free(&routing->server);
}

/**
 * Does the base cache already hold this record? -1 when nothing looked.
 *
 * The clause is *(config kind, id)*, so a name the pack gives no id is answered
 * **no** rather than "unknown": a record without an id cannot be a record the
 * cache holds. `*out_id` carries which of the two it was, because the two are
 * different findings and only one of them is about the cache.
 *
 * The id is resolved silently (`cp_name_find`, not `resolve_id`): a record the
 * gate is about to route away from the client must not produce the "has no id"
 * diagnostic the client path owns, or asking the question would change the
 * report.
 */
static int
record_in_base_cache(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_Routing* routing,
    const struct CP_MergedRecord* rec,
    int* out_id)
{
    *out_id = -1;
    if( !routing->base_open )
        return -1;
    *out_id = cp_name_find(ctx, type_id, rec->debugname);
    if( *out_id < 0 )
        return 0;
    return cp_group_find_id(&routing->base, *out_id) >= 0;
}

/**
 * Does this record state a field declared for the client?
 *
 * §2's decision table asks it of cell (b), where the answer decides whether a
 * server-only entity is losing something. A key the register does not mention is
 * one the client encoder receives untouched, so it counts; `client = drop` and
 * `client = error` do not.
 *
 * Reads the `param=<name>,...` spelling as well as the bare key, the way
 * `merged_value` does — `obj` states a declared field inside a param row, and a
 * reader that knew only one spelling would answer no for a record full of them.
 */
static int
record_states_client_field(
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec)
{
    for( int i = 0; i < rec->count; i++ )
    {
        const struct RSCache_RegisterField* field = cp_register_find(fields, rec->lines[i].key);

        if( !field && strcmp(rec->lines[i].key, "param") == 0 )
        {
            const char* value = rec->lines[i].value;
            const char* comma = strchr(value, ',');
            size_t n = comma ? (size_t)(comma - value) : strlen(value);
            char name[48];

            if( n < sizeof(name) )
            {
                memcpy(name, value, n);
                name[n] = 0;
                field = cp_register_find(fields, name);
            }
        }
        if( !field )
            return 1; /* unknown to the register, so the encoder sees it */
        if( field->client == RSCACHE_REGISTER_CLIENT_NATIVE ||
            field->client == RSCACHE_REGISTER_CLIENT_PARAM )
            return 1;
    }
    return 0;
}

/**
 * Does this entity belong in the client cache?
 *
 * Named, substrate, then the default — and the order is the rule. `<ns>.server`
 * naming a record does not take it off the client, because the files overlap;
 * what takes it off the client is that nothing puts it on, which for a record the
 * cache does not hold means no `<ns>.client` line.
 */
static int
routing_client_member(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct RSCache_Register* fields,
    struct CP_Routing* routing,
    const struct CP_MergedRecord* rec,
    int* errors)
{
    const struct CP_Type* type = cp_type(type_id);
    int in_cache;
    int id = -1;

    /* Not an entity, so no membership file names it and none should — see
     * `record_is_defaults_block`. The third of the three places that must agree
     * about it. */
    if( record_is_defaults_block(rec) )
        return record_is_client(rec, fields);

    in_cache = record_in_base_cache(ctx, type_id, routing, rec, &id);
    if( in_cache == 1 && rec->origin_rank > 0 )
        routing->rank1_in_cache++;
    if( in_cache == 0 && rec->origin_rank == 0 )
    {
        if( id < 0 )
            routing->rank0_nameless++;
        else
            routing->rank0_not_in_cache++;
    }

    if( lc_pack_find(&ctx->names.client_ours[type_id], rec->debugname) >= 0 )
    {
        routing->client_by_name++;
        return 1;
    }
    if( in_cache == 1 )
    {
        routing->client_by_substrate++;
        return 1;
    }
    /* An organized type (its list names no export): the revision's homes
     * hold the server's own records beside the cache's, every one at rank 0,
     * so rank 0 says nothing; the cache's are the ones pack/<rev>/client.crcs
     * says it holds (as the pure client asks, cp_pack.c). */
    if( cp_merge_organized(type_id) )
    {
        if( id >= 0 && cp_client_crcs_has(ctx, type_id, id) == 1 )
        {
            routing->client_by_substrate++;
            return 1;
        }
    }
    else if( rec->origin_rank == 0 )
    {
        /*
         * A rank-0 block is a cache record by construction.
         *
         * `configs/<rev>/all.<type>` is the machine export *of the cache*, so a record
         * the tree did not add is the client's whether or not it also has a
         * server half — which is exactly what pack/<rev>/<type>.server's own header
         * says: "the two files overlap rather than partition ... 'in the server
         * pack' means 'has a server half', not 'is exclusively ours'".
         *
         * The substrate clause above is the same statement asked of a base cache,
         * and it is the only one that used to be made. That works while `--base`
         * is given and silently inverts without it: `in_cache` can never be 1, so
         * every record named in <type>.server fell through to cell (b) and was
         * dropped from the client cache. On this tree that was 776 locs — the
         * doors among them, which is how it was found: castledoubledoorl loaded
         * as `pos -1`, absent from a group holding 61,418 of the namespace's
         * 62,194 records.
         *
         * Provenance, not the cache, is the authority here, so this answers the
         * same in both modes rather than depending on what was opened.
         */
        routing->client_by_rank0++;
        return 1;
    }
    if( cp_membership_has(&routing->server, rec->debugname) )
    {
        /* §2 cell (b): a server-only entity carrying a client field. Counted and
         * named, never fatal — this is what `records = server` has always done,
         * one entity at a time instead of one type at a time. */
        routing->server_only++;
        if( record_states_client_field(fields, rec) )
            routing->cell_b++;
        return 0;
    }
    if( cp_name_find_alloc(ctx, type_id, rec->debugname) >= 0 )
    {
        /* The allocation ledger claims it. A `pack/<rev>/<ns>.alloc` id is one
         * `ss_allocate.py` handed out past the cache's high-water mark, so the
         * record cannot be the cache's — and restating every allocated name in
         * `pack/<rev>/<ns>.server` would be a roster that has to agree with the
         * ledger by hand, which is the drift cell (c) kept finding (560 varps,
         * enums, params and structs allocated after the 2026-08-02 seeding,
         * plus every dbrow). The allocation is the membership; `<ns>.client`
         * can still put one on the client explicitly, which is why this clause
         * sits below the two files and the substrate. */
        routing->server_by_alloc++;
        routing->server_only++;
        return 0;
    }
    if( in_cache == 0 )
    {
        /* §2 cell (c): nothing claims it. The default still routes it, so the
         * cache does not move while the tree is being corrected — but the tree is
         * wrong until a file names it, and the exit status says so. */
        if( id < 0 )
            cp_warn(ctx, &routing->cell_c,
                    "%s [%s] is named by neither %s.client nor %s.server and "
                    "the world's id table (pack/<world>/%s.pack) gives it no id — nothing can claim it",
                    type->name, rec->debugname, type->name, type->name, type->name);
        else
            cp_warn(ctx, &routing->cell_c,
                    "%s [%s] is named by neither %s.client nor %s.server, and the "
                    "base cache does not hold %s %d — nothing claims this record",
                    type->name, rec->debugname, type->name, type->name, type->name, id);
        (*errors)++;
    }
    if( record_is_client(rec, fields) )
    {
        routing->client_by_default++;
        return 1;
    }
    routing->server_only++;
    return 0;
}

/**
 * May this entity have a band written for it?
 *
 * Asked after the band is built, so "states a server field" is a fact rather than
 * a guess. Answering "no" for a record that states one is §2 cell (a) and an
 * error: the tree declared a field the entity's own side cannot receive, which is
 * `client = error`'s shape one layer down — a statement the tree makes about
 * itself.
 *
 * No cache is consulted. `pack --server-only` opens none, and a server gate that
 * answered differently in the two modes would break the one property that mode
 * has: the bands it writes are the bands a full pack writes.
 */
static int
routing_server_member(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    struct CP_Routing* routing,
    const struct CP_MergedRecord* rec,
    int stated,
    int* errors)
{
    const struct CP_Type* type = cp_type(type_id);

    if( cp_membership_has(&routing->server, rec->debugname) )
    {
        routing->server_by_name++;
        return 1;
    }
    if( cp_name_find_alloc(ctx, type_id, rec->debugname) >= 0 )
    {
        /* The allocation ledger claims it for the server side, so it may carry
         * a band — the same clause the client gate applies, asked from the
         * other direction. `pack --server-only` can answer it identically: the
         * ledger is a tree file, no cache is consulted. */
        routing->band_by_alloc++;
        return 1;
    }
    if( !routing->server.present )
    {
        /* Nobody has stated this namespace's membership, so the old gate — field
         * presence — is still the answer. The count is the size of what is not
         * yet governed by a file. */
        routing->server_by_default++;
        return 1;
    }
    if( stated )
    {
        cp_warn(ctx, &routing->cell_a,
                "%s [%s] states %d field(s) fields/%s.ini routes to the server band, and "
                "%s.server does not name it — an entity cannot carry a field its own "
                "side does not receive",
                type->name, rec->debugname, stated, type->name, type->name);
        (*errors)++;
    }
    return 0;
}

/**
 * What the gate did, per namespace.
 *
 * Every line is a population and every population is named, because "the cache
 * did not move" is only evidence if the *reasons* it did not move are visible: a
 * record routed by its file and a record routed by the fallback produce the same
 * bytes and are not the same state of the tree.
 *
 * The two substrate lines are §8.2's demanded verification — every rank-0 record
 * present in the base cache, no rank-1-only record present — held here because
 * this is the pass with both the merge and the cache open.
 */
static void
routing_report_server(
    const struct CP_Type* type,
    const struct CP_Routing* routing)
{
    if( routing->server_by_name || routing->server_by_default )
        printf("  %-11s   server: %d by %s.server, %d by the field gate (no file)\n",
               type->name, routing->server_by_name, type->name, routing->server_by_default);
    if( routing->band_by_alloc )
        printf("  %-11s   server: %d band(s) of names in %s.names\n",
               type->name, routing->band_by_alloc, type->name);
}

static void
routing_report(
    const struct CP_Type* type,
    const struct RSCache_Register* fields,
    const struct CP_Routing* routing)
{
    if( routing->client_by_name || routing->client_by_substrate || routing->client_by_rank0 )
        printf("  %-11s   client: %d pinned in %s.names, %d because the base cache holds "
               "them, %d because rank 0 states them\n",
               type->name, routing->client_by_name, type->name, routing->client_by_substrate,
               routing->client_by_rank0);
    routing_report_server(type, routing);
    if( routing->server_only )
        printf("  %-11s   %d record(s) are not the client's: %d of them state a field "
               "declared for the client (plan §2 cell (b), counted)\n",
               type->name, routing->server_only, routing->cell_b);
    if( routing->server_by_alloc )
        printf("  %-11s   %d of those are named by %s.names — the name table is "
               "the membership\n",
               type->name, routing->server_by_alloc, type->name);
    if( routing->client_by_default )
        printf("  %-11s   %d record(s) no file names and the base cache does not hold "
               "reached the client through the gate membership replaced (rank 0, or "
               "`records = %s`%s)\n",
               type->name, routing->client_by_default,
               fields->records_client ? "client" : "server",
               fields->from_file ? "" : " — undeclared, so the default");
    if( !routing->base_open )
        printf("  %-11s   no base cache group: the substrate clause could not be asked, so "
               "every record fell back to the gate membership replaced\n",
               type->name);
    if( routing->rank0_not_in_cache )
        printf("  %-11s   %d record(s) configs/<rev>/all.%s states sit on an id the base cache "
               "does not hold\n",
               type->name, routing->rank0_not_in_cache, type->name);
    if( routing->rank0_nameless )
        printf("  %-11s   %d record(s) configs/<rev>/all.%s states have no id in "
               "the world's id table pack/<world>/%s.pack\n",
               type->name, routing->rank0_nameless, type->name, type->name);
    if( routing->rank1_in_cache )
        printf("  %-11s   %d record(s) only server/scripts states are in the base cache\n",
               type->name, routing->rank1_in_cache);
}

/* ---- defaults ------------------------------------------------------------ */

/*
 * A default is a value nobody stated about the record that reads it.
 *
 * Three things supply one, and this pass is the only place all three are in
 * view at once:
 *
 *   [default]          a type's defaults block — what every record "is" before
 *                      its own block applies. `npc_default.npc` said
 *                      `param=death_drop,bones`, so a Maiden blood spawn, whose
 *                      block said nothing about remains, left bones.
 *   engine built-in    a band field a record does not state is read back absent,
 *                      and the server answers with whatever its C seed holds
 *                      (`npc_def_builtin`: retaliate 1, wanderrange 5, ...).
 *                      This pass cannot see the number, and does not need to:
 *                      that the record left it out is the whole finding.
 *   param default      a tree param whose `default=` names a value
 *                      (`default=bones`, `default=human_ready`, `default=25`)
 *                      answers for every record that does not state it.
 *
 * Every one is a warning; `--defaults=error` makes the run fail while any
 * remain. A record states a band field by writing a value for it — `key=default`
 * is not a value (`merged_value` reads it as absent), so it is still a default.
 *
 * What is NOT a default here: a param whose `default=` is its type's own absence
 * (`null`, `-1`, `0`, `no`, empty). That is how a sparse param says "this record
 * has none" — `unbankable` on the thirty thousand objs that are bankable — and
 * the cache's own param table (`configs/<rev>/all.param`, rank 0) is the cache's data,
 * which the client reads by the same rule.
 */
struct CP_DefaultsTally
{
    /** Records leaving each band field unstated, and the first one's name. */
    int missing[RSCACHE_REGISTER_MAX];
    char sample[RSCACHE_REGISTER_MAX][64];
    int examined;
    /** Records leaving at least one band field unstated... */
    int records;
    /** ...of which these state none at all. */
    int silent;
    /** The type's `[default]` block, and the fields it states. */
    int have_block;
    int block_fields;
    struct RSCache_Presence block;
};

/** Note which of the type's band fields `record` (built from `rec`) left out. */
static void
defaults_note(
    struct CP_DefaultsTally* tally,
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec,
    const struct RSCache_BandRecord* record,
    int stated)
{
    int missing = 0;

    assert(tally);
    assert(fields);
    assert(rec);
    assert(record);
    if( record_is_defaults_block(rec) )
    {
        tally->have_block = 1;
        tally->block_fields = stated;
        tally->block = record->present;
        return;
    }
    tally->examined++;
    for( int f = 0; f < fields->band_count; f++ )
    {
        /* A band field that mirrors the client record's own (a dbtable's
         * `column`) is the cache record's statement, `=default` included: the
         * full-key check already makes rank 0 state it. */
        if( RSCache_PresenceHas(&record->present, f) ||
            fields->entries[f].client == RSCACHE_REGISTER_CLIENT_NATIVE )
            continue;
        if( !tally->missing[f] )
            snprintf(tally->sample[f], sizeof(tally->sample[f]), "%s", rec->debugname);
        tally->missing[f]++;
        missing++;
    }
    if( missing )
    {
        tally->records++;
        cp_records_note_default();
    }
    if( stated == 0 )
        tally->silent++;
}

/** One `--defaults-report` row per band field of `rec`. A list reports its
 *  tuple count, `empty` for a stated empty list. */
static void
defaults_report_record(
    struct CP_Ctx* ctx,
    const struct CP_Type* type,
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec,
    const struct RSCache_BandRecord* record)
{
    for( int f = 0; f < fields->band_count; f++ )
    {
        const struct RSCache_RegisterField* field = &fields->entries[f];
        int stated = RSCache_PresenceHas(&record->present, f);
        char scratch[512];
        const char* text = "";

        if( stated && field->wire == RSCACHE_REGISTER_WIRE_LIST )
        {
            int count = record->lists[f] ? record->lists[f]->count : 0;

            if( count )
                snprintf(scratch, sizeof(scratch), "list:%d", count);
            else
                snprintf(scratch, sizeof(scratch), "empty");
            text = scratch;
        }
        else if( stated )
        {
            text = merged_value(rec, field, scratch, sizeof(scratch));
            if( !text )
                text = "";
        }
        fprintf(ctx->defaults_report, "%s\t%s\t%s\t%d\t%s\n", type->name, rec->debugname,
                field->name, stated, text);
    }
}

/**
 * Print one type's defaults and add them to the run's count. On stdout, so the
 * incremental build replays it for a type it reuses (cp_incremental.c).
 */
static void
defaults_report(
    struct CP_Ctx* ctx,
    const struct CP_Type* type,
    const struct RSCache_Register* fields,
    const struct CP_DefaultsTally* tally)
{
    if( tally->have_block )
    {
        printf("  %-11s defaults: a [default] block states %d field(s) for every record that "
               "leaves them out\n",
               type->name, tally->block_fields);
        ctx->defaults_used++;
    }
    if( !tally->records )
        return;
    printf("  %-11s defaults: %d of %d record(s) leave a server field to a default "
           "(%d state none of the %d)\n",
           type->name, tally->records, tally->examined, tally->silent, fields->band_count);
    for( int f = 0; f < fields->band_count; f++ )
    {
        if( !tally->missing[f] )
            continue;
        printf("  %-11s   %-18s %6d  %-15s e.g. [%s]\n", type->name, fields->entries[f].name,
               tally->missing[f],
               tally->have_block && RSCache_PresenceHas(&tally->block, f) ? "from [default]"
                                                                          : "engine built-in",
               tally->sample[f]);
    }
    ctx->defaults_used += tally->records;
}

/**
 * Does a param's `default=` name a value, rather than its type's absence?
 * `value` is cleaned (`cp_value_clean`).
 */
static int
param_default_names_value(const char* value)
{
    static const char* const absent[] = { "", "null", "empty", "-1", "0", "no" };

    assert(value);
    if( cp_value_is_default(value) )
        return 0;
    for( size_t i = 0; i < sizeof(absent) / sizeof(absent[0]); i++ )
    {
        if( strcmp(value, absent[i]) == 0 )
            return 0;
    }
    return 1;
}

/**
 * The third kind: a param the tree declares (not one the cache's own table
 * states — those are rank 0) whose `default=` names a value.
 */
static void
params_defaults_check(
    struct CP_Ctx* ctx,
    const struct CP_MergeSet* merged)
{
    int count = 0;

    assert(ctx);
    assert(merged);
    for( int r = 0; r < merged->count; r++ )
    {
        const struct CP_MergedRecord* rec = &merged->records[r];
        const char* raw;
        char value[512];

        if( rec->origin_rank == 0 )
            continue;
        raw = key_line_value(rec, "default");
        if( !raw )
            continue;
        snprintf(value, sizeof(value), "%s", raw);
        cp_value_clean(value);
        if( !param_default_names_value(value) )
            continue;
        if( !count )
            printf("  %-11s defaults: tree params whose default names a value, read by every "
                   "record that does not state them:\n",
                   "param");
        printf("  %-11s   %-28s default=%s\n", "param", rec->debugname, value);
        count++;
    }
    ctx->defaults_used += count;
}

int
cp_defaults_verdict(struct CP_Ctx* ctx)
{
    assert(ctx);
    if( ctx->defaults_used == 0 )
        return 1;
    printf("Defaults: %d record(s) and param(s) rely on a value nobody stated (%s)\n",
           ctx->defaults_used,
           ctx->defaults_error ? "error: --defaults=error refuses the pack"
                               : "warning; --defaults=error refuses the pack");
    return !ctx->defaults_error;
}

/* cp_server_sink_set (cp_incremental.h): while set, the server half is handed
 * to it and nothing is written under the server directory. */
static const struct CP_ServerSink* g_server_sink;

void
cp_server_sink_set(const struct CP_ServerSink* sink)
{
    if( sink )
    {
        assert(sink->body);
        assert(sink->band);
    }
    g_server_sink = sink;
}

/** Write a type's `[default]` band at (RSCACHE_SERVERPACK_DEFAULTS_GROUP, kind). */
static int
server_defaults_write(
    const struct CP_Type* type,
    const char* server_dir,
    const uint8_t* band,
    uint32_t band_size)
{
    uint32_t archive_capacity = band_size + CP_SERVER_PACK_HEADER;
    uint32_t container_capacity =
        RSCache_ArchiveEncodeBound(archive_capacity, RSCACHE_ARCHIVE_COMPRESSION_NONE);
    uint8_t* archive = malloc(archive_capacity);
    uint8_t* container = malloc(container_capacity);
    uint32_t payload;
    uint32_t framed;
    int ok;

    assert(archive);
    assert(container);
    payload = cp_server_archive_build(band, band_size, archive, archive_capacity);
    framed = RSCache_ArchiveEncode(container, container_capacity, archive, payload,
                                   RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL);
    ok = payload && framed &&
         cp_server_write(server_dir, RSCACHE_SERVERPACK_DEFAULTS_GROUP,
                                      type->config_kind, container, (int)framed) == 0;
    if( !ok )
        fprintf(stderr, "cachepack: %s [default] failed to write its band\n", type->name);
    free(archive);
    free(container);
    return ok;
}

/**
 * Write one type's server bands.
 *
 * Runs off the *merged* record, not off `found[0]`: the fields here exist only in
 * the authored layer, which is the whole reason the merge was built.
 */
static int
pack_server_type(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_MergeSet* merged,
    struct CP_Routing* routing,
    const char* server_dir,
    struct CP_PackStats* stats)
{
    const struct CP_Type* type = cp_type(type_id);
    struct RSCache_Register fields;
    struct CP_FieldTally tally[RSCACHE_REGISTER_MAX];
    int unnamed = 0;
    int bad_ref = 0;

    RSCache_RegisterLoad(&fields, ctx->srcdir, type->name);
    if( fields.band_count <= 0 )
        return 1; /* nothing declared: nothing to write, and that is a valid tree */
    if( RSCache_RegisterCheck(&fields) != 0 )
    {
        fprintf(stderr, "cachepack: fields/%s.ini is not a register the server codec can read\n",
                type->name);
        return 0;
    }

    /* `ref` names a cachepack config type, and that is checked here rather than in
     * rscache_register.c, which knows no config type. A misspelling is
     * fatal: every symbolic value for that field would silently fall through to
     * "unresolved" and the pack would look merely incomplete. */
    for( int i = 0; i < fields.count; i++ )
    {
        if( fields.entries[i].ref[0] && cp_type_by_name(fields.entries[i].ref) < 0 )
        {
            fprintf(stderr, "cachepack: fields/%s.ini: [%s.%s] ref = `%s` is not a config type\n",
                    type->name, type->name, fields.entries[i].name, fields.entries[i].ref);
            bad_ref++;
        }
    }
    if( bad_ref )
        return 0;

    memset(tally, 0, sizeof(tally));
    if( !g_server_sink && ensure_dir_p(server_dir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", server_dir);
        return 0;
    }

    /* One record and one set of buffers for the whole type: a string or list
     * field has no fixed width, so the buffers grow to each record's bound, and
     * the record's strings and lists are released before the next is built. */
    struct RSCache_BandRecord record;
    uint8_t* band = NULL;
    uint8_t* archive = NULL;
    uint8_t* container = NULL;
    uint32_t band_capacity = 0;

    int defaults_written = 0;
    struct CP_DefaultsTally* defaults = calloc(1, sizeof(*defaults));

    assert(defaults);
    RSCache_BandRecordReset(&record);
    for( int r = 0; r < merged->count; r++ )
    {
        const struct CP_MergedRecord* rec = &merged->records[r];
        uint32_t band_size;
        uint32_t bound;
        uint32_t payload;
        uint32_t framed;
        int stated;
        int id = 0;

        cp_records_current(type_id, rec->debugname);
        RSCache_BandRecordFree(&record);
        stated = server_band_build(ctx, &fields, rec, tally, &record);
        /* Before the skip: a record that states no band field at all relies on a
         * default for every one of them. A tree block whose name it has no id
         * for is not a record here. */
        if( stated >= 0 &&
            (rec->origin_rank == 0 || record_is_defaults_block(rec) ||
             cp_name_find(ctx, type_id, rec->debugname) >= 0) )
        {
            defaults_note(defaults, &fields, rec, &record, stated);
            if( ctx->defaults_report )
                defaults_report_record(ctx, type, &fields, rec, &record);
        }
        if( stated <= 0 )
            continue; /* states nothing this register knows, or a list was refused */

        bound = RSCache_BandEncodeBound(&fields, &record);
        if( bound > band_capacity )
        {
            band_capacity = bound;
            band = realloc(band, band_capacity);
            archive = realloc(archive, band_capacity + CP_SERVER_PACK_HEADER);
            container = realloc(container, band_capacity + CP_SERVER_PACK_HEADER + 16);
            assert(band);
            assert(archive);
            assert(container);
        }

        /* The library's codec, the one the server decodes with: the stated
         * fields ascending by opcode, then the terminator. */
        band_size = RSCache_BandEncode(&fields, &record, band, band_capacity);

        if( record_is_defaults_block(rec) )
        {
            /* `[default]` is not an entity, but the server needs it: it is what
             * every record of the type is before its own band applies. */
            if( g_server_sink )
            {
                if( !g_server_sink->band(g_server_sink->user, type_id, -1, "default", &fields,
                                         &record) )
                    stats->failed++;
            }
            else if( !server_defaults_write(type, server_dir, band, band_size) )
                stats->failed++;
            defaults_written = 1;
            continue;
        }

        /*
         * The entity gate, after the band and before the id: whether the record
         * *has* a server half is now a statement in `pack/<rev>/<type>.server`, and the
         * band it built is the evidence for or against that statement. Asked here
         * rather than at the top of the loop so the field tallies — and the
         * unresolved-value diagnostics that reach the exit status — still see
         * every record, exactly as they did when provenance decided this.
         */
        /* A band field that mirrors a native client field (a dbtable's column
         * names) is the client side's own data; only the server-only fields
         * make a record a server entity in membership's sense. */
        {
            int server_stated = band_server_only_fields(&fields, &record);

            if( server_stated > 0 &&
                !routing_server_member(ctx, type_id, routing, rec, server_stated,
                                       &stats->membership_errors) )
                continue;
        }

        id = cp_name_find(ctx, type_id, rec->debugname);
        if( id < 0 )
        {
            cp_warn(ctx, &ctx->warn_unresolved_name,
                    "%s [%s] states server fields but has no id — add a line to "
                    "the world's id table, pack/<world>/%s.pack",
                    type->name, rec->debugname, type->name);
            unnamed++;
            continue;
        }

        if( g_server_sink )
        {
            if( !g_server_sink->band(g_server_sink->user, type_id, id, rec->debugname, &fields,
                                     &record) )
            {
                fprintf(stderr, "cachepack: %s [%s]: the server sink refused its band\n",
                        type->name, rec->debugname);
                stats->failed++;
                continue;
            }
            stats->server_records++;
            stats->server_bytes += (int)band_size;
            stats->server_fields += stated;
            continue;
        }

        payload = cp_server_archive_build(band, band_size, archive,
                                          band_capacity + CP_SERVER_PACK_HEADER);
        if( !payload )
            continue;
        /*
         * Stored, not compressed. A band is tens of bytes; gzip's header alone is
         * larger than most of them, and the container's own length fields already
         * bound the read.
         */
        framed = RSCache_ArchiveEncode(container, band_capacity + CP_SERVER_PACK_HEADER + 16,
                                       archive, payload,
                                       RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL);
        if( !framed )
            continue;
        if( cp_server_write(server_dir, type->config_kind, id, container,
                                         (int)framed) != 0 )
        {
            fprintf(stderr, "cachepack: %s [%s] failed to write its server band\n", type->name,
                    rec->debugname);
            stats->failed++;
            continue;
        }
        stats->server_records++;
        stats->server_bytes += (int)framed;
        stats->server_fields += stated;
    }
    cp_records_current(type_id, NULL);
    /* No `[default]` block is still written, as an empty band, so the server
     * can tell "the tree states no defaults" from "this pack has none". */
    if( !defaults_written )
    {
        static const uint8_t empty_band[1] = { 0 };

        if( g_server_sink )
        {
            RSCache_BandRecordFree(&record);
            if( !g_server_sink->band(g_server_sink->user, type_id, -1, "default", &fields,
                                     &record) )
                stats->failed++;
        }
        else if( !server_defaults_write(type, server_dir, empty_band, 1) )
            stats->failed++;
    }
    RSCache_BandRecordFree(&record);
    free(band);
    free(archive);
    free(container);

    if( stats->server_records )
        printf("  %-11s server pack: %d record(s), %d field(s), %d bytes in idx%d\n", type->name,
               stats->server_records, stats->server_fields, stats->server_bytes,
               type->config_kind);
    for( int f = 0; f < fields.count; f++ )
    {
        const struct RSCache_RegisterField* field = &fields.entries[f];

        /* Both are errors that reach the exit status: the server reads only this
         * pack, so a value not written is a field the game reads back absent and
         * answers with its default — indistinguishable from a record that meant
         * the default. */
        if( tally[f].no_ref )
            cp_warn(ctx, &ctx->warn_unresolved_name,
                    "%s.%s: %d value(s) not written — `%s` is not a number, and fields/%s.ini "
                    "gives the field no `values`, `type` or `ref` to read it by",
                    type->name, field->name, tally[f].no_ref, tally[f].no_ref_sample, type->name);
        if( tally[f].unresolved )
            cp_warn(ctx, &ctx->warn_unresolved_name,
                    "%s.%s: %d value(s) not written — `%s` is the first that is not a %s",
                    type->name, field->name, tally[f].unresolved, tally[f].sample,
                    field->word_count ? "declared word"
                    : field->type_count ? field->types[0]
                    : field->ref[0]     ? field->ref
                                        : "number");
        if( tally[f].out_of_range )
            printf("  %-11s   %s: %d value(s) not written — %s does not fit u%d\n", type->name,
                   field->name, tally[f].out_of_range, tally[f].sample,
                   cp_register_wire_bytes(field->wire));
    }
    if( unnamed )
        printf("  %-11s   %d record(s) with server fields have no id\n", type->name, unnamed);
    defaults_report(ctx, type, &fields, defaults);
    free(defaults);
    return 1;
}

/* ---- the client view of a merged record ---------------------------------- */

/*
 * The other half of the split: what `cp_npc.c` is allowed to see.
 *
 * A merged record holds both bands at once. Handing it straight to the client
 * encoder would offer it `hitpoints` and `huntmode`, which it would report as
 * unknown keys and drop; handing it only rank 0 would lose the authored records
 * entirely. The register is what separates them, per key:
 *
 *   native   the encoder's own key — passed through untouched
 *   param:N  not a key at all to the encoder; folded into the record's param
 *            table under that param's *name*
 *   drop     server-only; never reaches the encoder
 *   error    the encoder must refuse, loudly, at build time
 *
 * A key the register does not mention is passed through, so a type with no
 * `fields/<type>.ini` behaves exactly as it did before this existed. That is what
 * keeps 15 of the 20 config types byte-identical without declaring anything.
 */
struct CP_ClientView
{
    struct CP_Config config;
    /** Lines this view synthesised and therefore owns. The rest point into the
     *  merged record, which outlives the view. */
    char** owned;
    int owned_count;
    int owned_capacity;
};

static void
client_view_free(struct CP_ClientView* view)
{
    for( int i = 0; i < view->owned_count; i++ )
        free(view->owned[i]);
    free(view->owned);
    free(view->config.lines);
    memset(view, 0, sizeof(*view));
}

static int
view_push(
    struct CP_ClientView* view,
    char* key,
    char* value,
    int owns_value)
{
    if( view->config.count == view->config.capacity )
    {
        int next = view->config.capacity ? view->config.capacity * 2 : 32;
        struct CP_ConfigLine* grown =
            (struct CP_ConfigLine*)realloc(view->config.lines, (size_t)next * sizeof(*grown));

        if( !grown )
            return 0;
        view->config.lines = grown;
        view->config.capacity = next;
    }
    if( owns_value )
    {
        if( view->owned_count == view->owned_capacity )
        {
            int next = view->owned_capacity ? view->owned_capacity * 2 : 16;
            char** grown = (char**)realloc(view->owned, (size_t)next * sizeof(*grown));

            if( !grown )
                return 0;
            view->owned = grown;
            view->owned_capacity = next;
        }
        view->owned[view->owned_count++] = value;
    }
    view->config.lines[view->config.count].key = key;
    view->config.lines[view->config.count].value = value;
    view->config.lines[view->config.count].line_no = 0;
    view->config.count++;
    return 1;
}

/** The param name a `param=<name>,...` line addresses. Mirrors cp_merge.c's own
 *  `map_subkey`, which is static there for the same reason it is static here. */
static void
map_subkey(
    const char* value,
    char* out,
    size_t out_size)
{
    const char* comma = strchr(value, ',');
    size_t length = comma ? (size_t)(comma - value) : strlen(value);

    if( length >= out_size )
        length = out_size - 1;
    memcpy(out, value, length);
    out[length] = '\0';
}

/** Does the record already state `param=<name>,...` itself? */
static int
states_param(
    const struct CP_MergedRecord* rec,
    const char* name)
{
    size_t length = strlen(name);

    for( int i = 0; i < rec->count; i++ )
    {
        const char* value = rec->lines[i].value;

        if( strcmp(rec->lines[i].key, "param") != 0 && strcmp(rec->lines[i].key, CP_KEY_SERVER_PARAM) != 0 )
            continue;
        if( strncmp(value, name, length) == 0 && value[length] == ',' )
            return 1;
    }
    return 0;
}

/*
 * Is `name` a server-only param: one of ours (a `pack/<rev>/param.names` row) that no
 * table pins? A client body must never carry one (docs/PACK_REVCONFIG.md, "The
 * wire"): no client cache holds the param, its id is ours to renumber, and in
 * the band (0x01000000 + n) opcode 249's 24-bit key cannot even hold it. A
 * Jagex param, and a pinned one of ours, is client-visible.
 */
static int
param_is_server_only(
    const struct CP_Ctx* ctx,
    const char* name)
{
    return lc_pack_find(&ctx->names.alloc[CP_TYPE_PARAM], name) >= 0 &&
           lc_pack_find(&ctx->names.client_ours[CP_TYPE_PARAM], name) < 0;
}

/* Whether the type a register describes (its `type` is the config type's
 * name) has full order rows (cp_order_full_rows). */
static int
register_full_rows(const struct RSCache_Register* fields)
{
    return cp_order_full_rows_named(fields->type);
}

/* Which record a client view is built from (client_view_build `project`). */
enum
{
    /* A world's own record on a pure client: as written, less the register's
     * server fields and the server-only params (a whole block states both). */
    CP_VIEW_AS_WRITTEN = 0,
    /* A server record: register fields projected into the param map. */
    CP_VIEW_PROJECTED = 1,
    /* A labelled revision's record on its pure client: as the cache stated it
     * (pure_revision_view finishes it). Params pass as written for a type with
     * full order rows (the row says which the cache stored); for another type a
     * server-only param or a dropped register field is left out. */
    CP_VIEW_REVISION = 2,
};

/*
 * The record as an encoder is handed it. `for_client` 1: a client body, so a
 * server-only param's line is left out (the server's own copy of the record,
 * built with 0, keeps every param, encoded in the server-body forms whose
 * 249 key is 4 bytes, RSCACHE_PARAM_KEY_U32). `out_withheld` counts the lines
 * left out.
 *
 * `project` 0 is the pure client's view (CP_Ctx.client_pure): the record is
 * the cache's export, so its params pass as they are (the cache holds none of
 * ours) and no register field is projected into it.
 */
static int
client_view_build(
    struct CP_Ctx* ctx,
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec,
    int project,
    struct CP_ClientView* view,
    int* out_projected,
    int* out_errors,
    int for_client,
    int* out_withheld)
{
    memset(view, 0, sizeof(*view));
    view->config.debugname = rec->debugname;

    /* `server_param=<name>,<value>` (docs/ORGANIZE.md, "The server's own
     * params"): the same param as a `param` line, for the SERVER only. A
     * client body never carries it; the server's record holds it exactly as a
     * `param` line. One name stated both ways is the client and the server
     * disagreeing: refused, naming the record. */
    for( int i = 0; i < rec->count; i++ )
    {
        char subkey[128];

        /* A `param` line is cache data: a param no client cache holds is the
         * server's, `server_param` (the owner's rule; docs/ORGANIZE.md).
         * Refused in either half's view, so a client-only build refuses it too. */
        if( strcmp(rec->lines[i].key, "param") != 0 || cp_value_is_default(rec->lines[i].value) )
            continue;
        map_subkey(rec->lines[i].value, subkey, sizeof(subkey));
        if( param_is_server_only(ctx, subkey) )
        {
            fprintf(stderr, "cachepack: %s [%s]: %s:%d: param `%s` is server only: write server_param\n",
                    fields->type, rec->debugname, rec->lines[i].origin ? rec->lines[i].origin : "?",
                    rec->lines[i].line_no, subkey);
            (*out_errors)++;
        }
    }
    for( int i = 0; i < rec->count; i++ )
    {
        char subkey[128];

        if( strcmp(rec->lines[i].key, CP_KEY_SERVER_PARAM) != 0 || cp_value_is_default(rec->lines[i].value) )
            continue;
        map_subkey(rec->lines[i].value, subkey, sizeof(subkey));
        for( int k = 0; k < rec->count; k++ )
        {
            char other[128];

            if( strcmp(rec->lines[k].key, "param") != 0 || cp_value_is_default(rec->lines[k].value) )
                continue;
            map_subkey(rec->lines[k].value, other, sizeof(other));
            if( strcmp(other, subkey) == 0 )
            {
                fprintf(stderr,
                        "cachepack: %s [%s]: param `%s` is stated as `param` and as `server_param`: the "
                        "client and the server would disagree (state it once)\n",
                        fields->type, rec->debugname, subkey);
                (*out_errors)++;
                break;
            }
        }
    }
    for( int i = 0; i < rec->count; i++ )
    {
        /* `patrol3=...` is a line of the indexed field `patrol`. */
        const struct RSCache_RegisterField* field;
        struct CP_MergedLine line = rec->lines[i];

        if( strcmp(line.key, CP_KEY_SERVER_PARAM) == 0 )
        {
            if( for_client || cp_value_is_default(line.value) )
            {
                (*out_withheld) += !cp_value_is_default(line.value);
                continue;
            }
            /* The server's copy: a param line like any other. */
            line.key = (char*)"param";
        }
        field = cp_register_find_line(fields, line.key);

        /*
         * A `param=<name>,...` line is looked up by the *param name*, not by the
         * key `param`.
         *
         * `obj` states exactly one authored field and states it that way:
         * `param=levelrequire,attack,60`. The register declares `[obj.levelrequire]
         * client = drop`, and without this the filter would see the key `param`,
         * find no declaration, and hand `cp_obj.c` a line whose middle column is a
         * stat name where a param kind belongs.
         */
        /* A pure client's record is the cache's export (`project` off): every
         * `param=` line in it is a param the cache's own record carries, so it
         * stays, whatever the register says the tree's value of it is for
         * (`[npc.attackrate] client = drop` is param 14, which Jagex's npcs
         * state). */
        if( !field && strcmp(line.key, "param") == 0 &&
            (project == CP_VIEW_AS_WRITTEN ||
             (project == CP_VIEW_REVISION && register_full_rows(fields))) )
        {
            /* A world's own record is written WHOLE (its client keys and its
             * server fields in one block, as the editor writes it): a client
             * body keeps the params a client can hold and leaves out the
             * server-only ones, as the server's projection does. The
             * register's server fields are left out below (not `native`). */
            if( project == CP_VIEW_AS_WRITTEN && for_client )
            {
                char subkey[128];

                map_subkey(line.value, subkey, sizeof(subkey));
                if( param_is_server_only(ctx, subkey) )
                {
                    (*out_withheld)++;
                    continue;
                }
            }
            if( !view_push(view, line.key, line.value, 0) )
                return 0;
            continue;
        }
        if( !field && strcmp(line.key, "param") == 0 )
        {
            char subkey[128];

            map_subkey(line.value, subkey, sizeof(subkey));
            if( for_client && param_is_server_only(ctx, subkey) )
            {
                (*out_withheld)++;
                continue;
            }
            field = cp_register_find(fields, subkey);
            /* Only a field SPELLED as a param owns `param=<name>,...` lines; one
             * spelled as a key that happens to share a real param's name (obj's
             * `levelrequire<N>=` and the cache's param 436 `levelrequire`) does
             * not, and stripping the param's line would drop it from the record. */
            if( field && field->text != RSCACHE_REGISTER_TEXT_PARAM )
                field = NULL;
            /* A projected field states the param *is* how it reaches the client, so
             * the line stays. Only `drop` and `error` strip it. */
            if( field && field->client == RSCACHE_REGISTER_CLIENT_PARAM )
                field = NULL;
        }

        if( field )
        {
            if( field->client == RSCACHE_REGISTER_CLIENT_ERROR )
            {
                fprintf(stderr,
                        "cachepack: %s [%s]: `%s` is declared `client = error` and the record "
                        "states it — the cache cannot express this field\n",
                        fields->type, rec->debugname, field->name);
                (*out_errors)++;
                continue;
            }
            if( field->client != RSCACHE_REGISTER_CLIENT_NATIVE )
                continue; /* param:N is injected below; drop never reaches the encoder */
        }
        if( !view_push(view, line.key, line.value, 0) )
            return 0;
    }

    /*
     * Then the projection.
     *
     * Skipped when the record states the param itself: `configs/<rev>/all.npc` already
     * carries `param=attackrate,int,4` for 2,196 npcs, and injecting a second
     * entry for the same param would write the map twice. The record's own
     * statement is also the *merged* one, so an authored override has already won
     * by the time this runs.
     */
    for( int f = 0; project == CP_VIEW_PROJECTED && f < fields->count; f++ )
    {
        const struct RSCache_RegisterField* field = &fields->entries[f];
        char scratch[512];
        const char* text;
        char* line;
        int value = 0;
        int param_id;

        if( field->client != RSCACHE_REGISTER_CLIENT_PARAM || !field->param_name[0] )
            continue;
        if( for_client && param_is_server_only(ctx, field->param_name) )
        {
            /* The register says the field reaches the client as this param,
             * and the tables say no client holds the param: they disagree. */
            fprintf(stderr,
                    "cachepack: %s [%s]: `client = param:%s` projects onto a server-only param "
                    "-- pin it in pack/<rev>/param.names, or route the field to the server\n",
                    fields->type, rec->debugname, field->param_name);
            (*out_errors)++;
            continue;
        }
        text = merged_value(rec, field, scratch, sizeof(scratch));
        if( !text || states_param(rec, field->param_name) )
            continue;
        if( !resolve_field_value(ctx, field, text, &value) )
            continue; /* already tallied by the band pass */

        param_id = cp_name_find(ctx, CP_TYPE_PARAM, field->param_name);
        if( param_id < 0 )
        {
            cp_warn(ctx, &ctx->warn_unresolved_name,
                    "%s [%s]: `client = param:%s` names no param in configs/<rev>/all.param.compack",
                    fields->type, rec->debugname, field->param_name);
            continue;
        }
        line = (char*)malloc(600);
        assert(line);
        /* The one param spelling, `param=<name>,<value>`; the kind is the
         * param's declared type, as for every other param line. */
        snprintf(line, 600, "%s,%d", field->param_name, value);
        if( !view_push(view, (char*)"param", line, 1) )
        {
            free(line);
            return 0;
        }
        (*out_projected)++;
    }

    /*
     * A client key whose every line was routed away still has to be stated.
     *
     * `doors.loc` overlays a loc's `param=default` with `param=next_loc_stage,...`
     * lines that all go to the server band, which leaves the client record with no
     * `param` line at all -- and a client record states every key of its type
     * (cp_keys.c). Once nothing of the key reaches the client, the client record
     * does not state the field: `param=default`. Only the type's own keys are
     * restored; a stripped server field (`hitpoints`) is not a client key.
     */
    {
        int type_id = cp_type_by_name(fields->type);
        const struct CP_Type* type;

        assert(type_id >= 0);
        type = cp_type((enum CP_TypeId)type_id);
        for( int i = 0; i < rec->count; i++ )
        {
            const char* key = rec->lines[i].key;
            const struct CP_KeySpec* spec = cp_key_spec(ctx, type, key);
            int stated = 0;

            if( !spec )
                continue;
            for( int v = 0; v < view->config.count && !stated; v++ )
                stated = cp_key_spec(ctx, type, view->config.lines[v].key) == spec;
            if( stated )
                continue;
            if( !view_push(view, (char*)spec->key, (char*)CP_VALUE_DEFAULT, 0) )
                return 0;
        }
    }
    return 1;
}

/*
 * A labelled revision's record on its pure client, finished: the block states
 * what the server uses and the client is Jagex's, so
 *
 *   - a `param=` line whose param the cache did not store (its full order
 *     row's `249[...]`, cp_order_params) is the server's alone and is left out
 *     (a type with full rows; the rest of the keys the cache did not state are
 *     left out by cp_order_apply's `stated_only`);
 *   - a key the declared-differences list (`[sources] client_keys`) names for
 *     this record takes the list's value, the cache's.
 *
 * Returns 0 (reported) for a type with full rows whose record has no row.
 */
/** The `param=<name>,...` line of `rec` for `name`, for a message's file:line. */
static const struct CP_MergedLine*
merged_param_line(
    const struct CP_MergedRecord* rec,
    const char* name)
{
    size_t n = strlen(name);

    for( int i = 0; i < rec->count; i++ )
    {
        if( strcmp(rec->lines[i].key, "param") == 0 && strncmp(rec->lines[i].value, name, n) == 0
            && rec->lines[i].value[n] == ',' )
            return &rec->lines[i];
    }
    return NULL;
}

static int
pure_revision_view(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const struct CP_MergedRecord* rec,
    struct CP_ClientView* view)
{
    const struct CP_Type* type = cp_type(type_id);

    if( cp_order_full_rows(type_id) )
    {
        int stored[512];
        int count = cp_order_params(ctx, type_id, id, stored, 512);
        int w = 0;
        int params = 0;

        if( count < 0 )
        {
            fprintf(stderr,
                    "cachepack: %s [%s]: no row in %s's order file, so which keys the cache "
                    "states is unknown: re-run `cachepack unpack %s <cache>`\n",
                    type->name, rec->debugname, ctx->rev_name, ctx->rev_name);
            return 0;
        }
        assert(count <= 512);
        for( int l = 0; l < view->config.count; l++ )
        {
            struct CP_ConfigLine line = view->config.lines[l];
            int keep = 1;

            if( strcmp(line.key, "param") == 0 && !cp_value_is_default(line.value) )
            {
                char subkey[128];
                int param;
                int listed = 0;

                map_subkey(line.value, subkey, sizeof(subkey));
                param = cp_name_find(ctx, CP_TYPE_PARAM, subkey);
                for( int k = 0; k < count && !listed; k++ )
                    listed = stored[k] == param;
                /* Every `param` line is in the client (the owner's rule): a
                 * Jagex param this record's row does not list is the
                 * server's, `server_param` (docs/ORGANIZE.md). */
                if( !listed )
                {
                    const struct CP_MergedLine* at = merged_param_line(rec, subkey);

                    fprintf(stderr,
                            "cachepack: %s [%s]: %s:%d: param `%s`: Jagex's cache does not state it on "
                            "this record: write server_param\n",
                            type->name, rec->debugname, at && at->origin ? at->origin : "?",
                            at ? at->line_no : 0, subkey);
                    return 0;
                }
                params++;
            }
            else if( strcmp(line.key, "param") == 0 )
                keep = 0;
            if( keep )
                view->config.lines[w++] = line;
        }
        view->config.count = w;
        if( !params && !view_push(view, (char*)"param", (char*)CP_VALUE_DEFAULT, 0) )
            return 0;
    }
    for( int l = 0; ctx->client_keys_on && l < view->config.count; l++ )
    {
        char entry[512];
        const char* want = entry;
        char* const* found;

        snprintf(entry, sizeof(entry), "%s %s %s", type->name, view->config.lines[l].key,
                 rec->debugname);
        found = bsearch(&want, ctx->client_keys, (size_t)ctx->client_key_count,
                        sizeof(*ctx->client_keys), ck_compare);
        if( found )
            view->config.lines[l].value = ctx->client_key_values[found - ctx->client_keys];
    }
    return 1;
}

/**
 * Write the name tables of the namespaces the cache has no table for.
 *
 * `stat` and `category` are not records the client ignores — they are types it
 * has no concept of. They have lived as `pack/<rev>/<ns>.pack` text re-read at every
 * boot, which is the same problem the server band removed for npc, so they get
 * the same destination: an archive in `server/pack`, at a group id from the
 * reserved space `cp_fields.h` justifies.
 *
 * Flat rather than an opcode band, because that is what they are. A band is a
 * per-record overlay carrying fields; these are one small table of `id -> name`
 * with no fields at all, so the payload is the table and the `kind` byte in the
 * header says which grammar it is.
 */
static int
pack_server_names(
    struct CP_Ctx* ctx,
    const char* server_dir)
{
    /* A names-only pack has no band record to create this directory first. */
    if( ensure_dir_p(server_dir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", server_dir);
        return 0;
    }
    int group_count = 0;
    const struct CP_ServerGroup* groups = cp_server_groups(&group_count);

    for( int g = 0; g < group_count; g++ )
    {
        char path[1200];
        struct LC_Pack pack;
        int* ids;
        const char** names;
        int count = 0;
        uint8_t* table;
        uint32_t table_size;
        uint8_t* archive;
        uint32_t payload;
        uint8_t* container;
        uint32_t framed;
        uint32_t bound;

        {
            char pack_dir[1100];
            cp_tree_dir(pack_dir, sizeof(pack_dir), ctx->srcdir, "pack");
            snprintf(path, sizeof(path), "%s/%s.pack", pack_dir, groups[g].name);
        }
        memset(&pack, 0, sizeof(pack));
        /* A missing file is a normal state: `lc_pack_load` returns an empty
         * pack, `max` 0. `cachepack pack` on a tree with no
         * `server/pack/<name>.pack` once segfaulted here on a NULL table. */
        if( !lc_pack_load(&pack, path, groups[g].name, 1) || pack.max <= 0 )
        {
            /* Absent is a normal state, not a failure: a tree that has not named
             * a namespace yet simply has no table to emit. */
            lc_pack_free(&pack);
            continue;
        }

        ids = (int*)malloc(sizeof(*ids) * (size_t)pack.count);
        names = (const char**)malloc(sizeof(*names) * (size_t)pack.count);
        if( !ids || !names )
        {
            free(ids);
            free(names);
            lc_pack_free(&pack);
            return 0;
        }
        /* Sparse in, sparse out. An id the pack does not list gets no entry —
         * the same rule `lc_pack_save_sparse` follows, and the reason the table
         * carries its ids rather than implying them from position. */
        LC_PACK_FOR_EACH(&pack, id)
        {
            if( !lc_pack_name(&pack, id) )
                continue;
            ids[count] = id;
            names[count] = lc_pack_name(&pack, id);
            count++;
        }
        if( count == 0 )
        {
            free(ids);
            free(names);
            lc_pack_free(&pack);
            continue;
        }

        bound = 2;
        for( int i = 0; i < count; i++ )
            bound += 4 + (uint32_t)strlen(names[i]) + 1;
        table = (uint8_t*)malloc(bound);
        archive = (uint8_t*)malloc(bound + CP_SERVER_PACK_HEADER);
        container = (uint8_t*)malloc(bound + CP_SERVER_PACK_HEADER + 16);
        if( !table || !archive || !container )
        {
            free(table);
            free(archive);
            free(container);
            free(ids);
            free(names);
            lc_pack_free(&pack);
            return 0;
        }

        table_size = cp_server_names_encode(ids, names, count, table, bound);
        payload = table_size
                      ? cp_server_archive_build_payload(
                            CP_SERVER_PAYLOAD_NAMES, table, table_size, archive,
                            bound + CP_SERVER_PACK_HEADER)
                      : 0;
        framed = payload ? RSCache_ArchiveEncode(container,
                                                 bound + CP_SERVER_PACK_HEADER + 16, archive,
                                                 payload, RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL)
                         : 0;
        if( !framed ||
            cp_server_write(server_dir, groups[g].group, 0, container, (int)framed) !=
                0 )
        {
            fprintf(stderr, "cachepack: %s: failed to write its name table\n", groups[g].name);
            free(table);
            free(archive);
            free(container);
            free(ids);
            free(names);
            lc_pack_free(&pack);
            return 0;
        }
        printf("  %-11s server pack: %d name(s), %d bytes in idx%d\n", groups[g].name, count,
               (int)framed, groups[g].group);
        free(table);
        free(archive);
        free(container);
        free(ids);
        free(names);
        lc_pack_free(&pack);
    }
    return 1;
}

/** One record's client encoding, held until its archive is full. */
struct ServerRecordBody
{
    int id;
    uint8_t* bytes;
    uint32_t size;
};

static int
server_record_body_order(
    const void* a,
    const void* b)
{
    const struct ServerRecordBody* x = a;
    const struct ServerRecordBody* y = b;

    return x->id < y->id ? -1 : x->id > y->id;
}

/** Write `bodies[0, count)` — one archive's worth, ids ascending — to the pack. */
static int
server_records_archive_write(
    const struct CP_Type* type,
    const char* server_dir,
    const struct ServerRecordBody* bodies,
    int count,
    struct CP_PackStats* stats)
{
    int ids[1 << RSCACHE_SERVERPACK_RECORDS_SHIFT];
    const uint8_t* datas[1 << RSCACHE_SERVERPACK_RECORDS_SHIFT];
    uint32_t sizes[1 << RSCACHE_SERVERPACK_RECORDS_SHIFT];
    uint32_t body_bytes = 0;
    uint32_t payload_capacity;
    uint32_t payload_size;
    uint32_t framed_size;
    uint32_t container_capacity;
    uint32_t container_size;
    uint8_t* payload;
    uint8_t* container;
    int ok;

    assert(count > 0);
    assert(count <= (1 << RSCACHE_SERVERPACK_RECORDS_SHIFT));
    /* The band writer makes the directory only for a type with register
     * fields; a tree whose types have none (a test fixture, a fresh unpack)
     * reaches here first, and the archive write cannot create it. */
    if( ensure_dir_p(server_dir) != 0 )
    {
        fprintf(stderr, "cachepack: cannot create %s\n", server_dir);
        return 0;
    }
    for( int i = 0; i < count; i++ )
    {
        ids[i] = bodies[i].id;
        datas[i] = bodies[i].bytes;
        sizes[i] = bodies[i].size;
        body_bytes += bodies[i].size;
    }
    payload_capacity = RSCache_ServerPackRecordsBound(count, body_bytes) + RSCACHE_SERVERPACK_HEADER;
    payload = malloc(payload_capacity);
    assert(payload);
    /* Encoded past the header's room, then framed in place. */
    payload_size = RSCache_ServerPackRecordsEncode(ids, datas, sizes, count,
                                                   payload + RSCACHE_SERVERPACK_HEADER,
                                                   payload_capacity - RSCACHE_SERVERPACK_HEADER);
    framed_size = RSCache_ServerPackFrame(RSCACHE_SERVERPACK_KIND_RECORDS,
                                          payload + RSCACHE_SERVERPACK_HEADER, payload_size,
                                          payload, payload_capacity);
    container_capacity = RSCache_ArchiveEncodeBound(framed_size, RSCACHE_ARCHIVE_COMPRESSION_GZIP);
    container = malloc(container_capacity);
    assert(container);
    container_size = RSCache_ArchiveEncode(container, container_capacity, payload, framed_size,
                                           RSCACHE_ARCHIVE_COMPRESSION_GZIP, NULL);
    ok = container_size > 0 &&
         cp_server_write(server_dir, RSCache_ServerPackRecordsGroup(type->config_kind),
                                      RSCache_ServerPackRecordsArchive(bodies[0].id), container,
                                      (int)container_size) == 0;
    if( !ok )
        fprintf(stderr, "cachepack: %s: failed to write client records %d..%d to the server pack\n",
                type->name, bodies[0].id, bodies[count - 1].id);
    else
    {
        stats->server_client_records += count;
        stats->server_client_bytes += (int)container_size;
    }
    free(payload);
    free(container);
    return ok;
}

/**
 * The client half of every record, into the server pack.
 *
 * The server reads its records from here, not from a client cache: a server-only
 * enum or dbrow has a client-format body and no client cache to live in, and a
 * client cache baked from an older tree would hand the server an older record.
 * These bytes are what the client codec of the type encodes from the same merged
 * view `pack_type` encodes for the client — every record that has an id, whichever
 * side membership routes it to, because the server needs a server-only record's
 * body as much as a shared one's.
 *
 * Not here: `[default]` (not a record).
 */
static int
compare_int(
    const void* a,
    const void* b)
{
    int x = *(const int*)a;
    int y = *(const int*)b;

    return x < y ? -1 : x > y;
}

/** Write a type's client-routed ids at (RSCACHE_SERVERPACK_CLIENT_IDS_GROUP, kind). */
static int
server_client_ids_write(
    const struct CP_Type* type,
    const char* server_dir,
    int* ids,
    int count)
{
    uint32_t payload_capacity = 4 + 4 * (uint32_t)count + RSCACHE_SERVERPACK_HEADER;
    uint8_t* payload = malloc(payload_capacity);
    uint32_t payload_size;
    uint32_t framed;
    uint32_t container_capacity;
    uint8_t* container;
    uint32_t container_size;
    int ok;

    assert(payload);
    qsort(ids, (size_t)count, sizeof(*ids), compare_int);
    payload_size = RSCache_ServerPackIdsEncode(ids, count, payload + RSCACHE_SERVERPACK_HEADER,
                                               payload_capacity - RSCACHE_SERVERPACK_HEADER);
    framed = RSCache_ServerPackFrame(RSCACHE_SERVERPACK_KIND_IDS, payload + RSCACHE_SERVERPACK_HEADER,
                                     payload_size, payload, payload_capacity);
    container_capacity = RSCache_ArchiveEncodeBound(framed, RSCACHE_ARCHIVE_COMPRESSION_GZIP);
    container = malloc(container_capacity);
    assert(container);
    container_size = RSCache_ArchiveEncode(container, container_capacity, payload, framed,
                                           RSCACHE_ARCHIVE_COMPRESSION_GZIP, NULL);
    ok = container_size > 0 &&
         cp_server_write(server_dir, RSCACHE_SERVERPACK_CLIENT_IDS_GROUP,
                                      type->config_kind, container, (int)container_size) == 0;
    if( !ok )
        fprintf(stderr, "cachepack: %s: failed to write its client ids\n", type->name);
    free(payload);
    free(container);
    return ok;
}

/*
 * `client_ids`: the ids the full pack just wrote into the client cache, or NULL in
 * `--server-only` mode, where the routing gate is asked here instead (on a copy
 * of `routing`, so its counters are not counted twice).
 */
static int
pack_server_records_in(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_MergeSet* merged,
    const char* server_dir,
    struct CP_PackStats* stats,
    struct CP_Routing* routing,
    const int* client_ids,
    int client_id_count)
{
    const struct CP_Type* type = cp_type(type_id);
    const struct RSCache_Register* fields = cp_ctx_fields(ctx, type_id);
    struct ServerRecordBody* bodies;
    uint8_t* buffer;
    int count = 0;
    int projected = 0;
    int view_errors = 0;
    int withheld = 0;
    int ok = 1;

    assert(type->pack);
    bodies = malloc((size_t)(merged->count + 1) * sizeof(*bodies));
    assert(bodies);
    buffer = malloc(64 * 1024);
    assert(buffer);
    for( int r = 0; r < merged->count; r++ )
    {
        const struct CP_MergedRecord* rec = &merged->records[r];
        struct CP_ClientView view;
        int id = 0;
        uint32_t size;

        cp_records_current(type_id, rec->debugname);
        if( record_is_defaults_block(rec) )
            continue;
        if( !resolve_id(ctx, type_id, rec->debugname, &id) )
        {
            stats->failed++;
            continue;
        }
        if( !client_view_build(ctx, fields, rec, CP_VIEW_PROJECTED, &view, &projected, &view_errors, 0,
                               &withheld) )
        {
            client_view_free(&view);
            stats->failed++;
            continue;
        }
        size = type->pack(ctx, id, &view.config, buffer, 64 * 1024);
        client_view_free(&view);
        if( size == 0 )
        {
            fprintf(stderr, "cachepack: %s [%s] failed to encode for the server pack\n",
                    type->name, rec->debugname);
            stats->failed++;
            continue;
        }
        if( g_server_sink )
        {
            if( !g_server_sink->body(g_server_sink->user, type_id, id, rec->debugname, buffer,
                                     size) )
            {
                fprintf(stderr, "cachepack: %s [%s]: the server sink refused its body\n",
                        type->name, rec->debugname);
                stats->failed++;
            }
            else
            {
                stats->server_client_records++;
                stats->server_client_bytes += (int)size;
            }
            continue;
        }
        bodies[count].id = id;
        bodies[count].bytes = malloc(size);
        assert(bodies[count].bytes);
        memcpy(bodies[count].bytes, buffer, size);
        bodies[count].size = size;
        count++;
    }
    cp_records_current(type_id, NULL);
    free(buffer);

    if( g_server_sink )
    {
        /* Handed over record by record; the archives, their id check and the
         * client-id set are the sink's to lay out. */
        free(bodies);
        printf("  %-11s server: %d client body(ies), %d bytes to the sink", type->name,
               stats->server_client_records, stats->server_client_bytes);
        printf("\n");
        if( view_errors )
        {
            fprintf(stderr, "cachepack: %s: %d line(s) refused (above: a `client = error` field, or a param stated "
                    "as the wrong kind)\n",
                    type->name, view_errors);
            return 0;
        }
        return stats->failed == 0;
    }

    qsort(bodies, (size_t)count, sizeof(*bodies), server_record_body_order);
    for( int i = 1; i < count; i++ )
    {
        if( bodies[i].id == bodies[i - 1].id )
        {
            fprintf(stderr, "cachepack: %s: two records share id %d\n", type->name, bodies[i].id);
            ok = 0;
        }
    }
    for( int first = 0; ok && first < count; )
    {
        int archive = RSCache_ServerPackRecordsArchive(bodies[first].id);
        int end = first;

        while( end < count && RSCache_ServerPackRecordsArchive(bodies[end].id) == archive )
            end++;
        ok = server_records_archive_write(type, server_dir, bodies + first, end - first, stats);
        first = end;
    }
    for( int i = 0; i < count; i++ )
        free(bodies[i].bytes);
    free(bodies);

    /* Which of these records the client cache holds too: its array bounds. */
    {
        int* ids = malloc(((size_t)merged->count + (size_t)client_id_count + 1) * sizeof(int));
        int count = 0;

        assert(ids);
        if( client_ids )
        {
            memcpy(ids, client_ids, (size_t)client_id_count * sizeof(int));
            count = client_id_count;
        }
        else
        {
            const struct RSCache_Register* fields_view = cp_ctx_fields(ctx, type_id);
            struct CP_Routing scratch = *routing;
            int scratch_errors = 0;

            for( int r = 0; r < merged->count; r++ )
            {
                const struct CP_MergedRecord* rec = &merged->records[r];
                int id = cp_name_find(ctx, type_id, rec->debugname);

                if( record_is_defaults_block(rec) || id < 0 )
                    continue;
                if( routing_client_member(ctx, type_id, fields_view, &scratch, rec,
                                          &scratch_errors) )
                    ids[count++] = id;
            }
        }
        if( ok && !server_client_ids_write(type, server_dir, ids, count) )
            ok = 0;
        free(ids);
    }

    printf("  %-11s server pack: %d client record(s), %d bytes in idx%d", type->name,
           stats->server_client_records, stats->server_client_bytes,
           RSCache_ServerPackRecordsGroup(type->config_kind));
    printf("\n");
    if( view_errors )
    {
        fprintf(stderr, "cachepack: %s: %d line(s) refused (above: a `client = error` field, or a param stated "
                    "as the wrong kind)\n",
                type->name, view_errors);
        ok = 0;
    }
    return ok && stats->failed == 0;
}

/*
 * The server's own records are read and written in the server-body forms: the
 * revision widened by `param` (osrs243_param, osrs243_loc_npc_obj_param), whose
 * opcode-249 key is 4 bytes, so a server-only param in the band (0x01000000 +
 * n) is a param like any other there. The client output stays in its own
 * revision's forms, which refuse such a key; the routing keeps it out of them.
 * The server decodes the server pack with the same widening
 * (ToriRSServer_PackProfile).
 */
static int
pack_server_records(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const struct CP_MergeSet* merged,
    const char* server_dir,
    struct CP_PackStats* stats,
    struct CP_Routing* routing,
    const int* client_ids,
    int client_id_count)
{
    struct RSCache client_profile = ctx->profile;
    struct RSCache server_profile = ctx->profile;
    int ok;

    /* A revision with no param forms (only osrs243 has them) keeps its own:
     * a record of it that carries a band param fails to encode, by name. */
    if( RSCache_ProfileWiden(&server_profile,
                             RSCache_ProfileWide(&server_profile) | RSCACHE_WIDE_PARAM) )
        ctx->profile = server_profile;
    ok = pack_server_records_in(ctx, type_id, merged, server_dir, stats, routing, client_ids,
                                client_id_count);
    ctx->profile = client_profile;
    return ok;
}

static void merge_stash_put(enum CP_TypeId type, const char* const* found, int found_count,
                            int delta, struct CP_MergeSet* merged);
static int merge_stash_take(enum CP_TypeId type, const char* const* found, int found_count,
                            int delta, struct CP_MergeSet* out);

static int
pack_type(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    struct RSCache_Dat2Edit* edit,
    int config_table,
    const char* server_dir,
    struct CP_PackStats* stats)
{
    const struct CP_Type* type = cp_type(type_id);
    memset(stats, 0, sizeof(*stats));

    if( type->flags & CP_TYPE_NO_ENCODER )
    {
        printf("  %-11s skipped (no encoder; source records kept)\n", type->name);
        return 1;
    }

    /*
     * Found by walking, not by constructing a path.
     *
     * `configs/<rev>/all.<type>` was the only place a config record could live, and the
     * packer knew that as a `snprintf`. Discovery by extension is what lets a
     * second layer exist at all — the `server/scripts` tree states the same types in
     * the same grammar — so the path stops being knowledge the packer holds and
     * becomes something the tree answers.
     *
     * Still one file per type at this phase: `configs/` is the only root, so this
     * finds exactly what the `snprintf` found and the packed bytes are unchanged.
     * That is the bar for the change.
     */
    const char* found[CP_PACK_MAX_SOURCES];
    int found_count = cp_walk_find(&ctx->walk, type->name, found, CP_PACK_MAX_SOURCES);
    struct CP_MergeSet merged;
    struct RSCache_Register fields;
    struct CP_Routing routing;
    int projected = 0;
    int view_errors = 0;
    int withheld = 0;
    int ok = 1;

    if( found_count <= 0 )
    {
        /* A type the source tree does not carry is not an error: a partial unpack
         * is a normal thing to want, and the base cache still holds those records. */
        printf("  %-11s no source file\n", type->name);
        return 1;
    }

    /* A following build may pack only the records that moved (cp_records.h):
     * `delta` says this half does. */
    int delta = cp_records_type_begin(ctx, type_id, found, found_count, server_dir == NULL);

pack_again:
    /*
     * Merge every layer into one record set, then split it in two.
     *
     * Both encoders now run from the *same* merged record — the shape
     * `opcode_codec.h` describes and LostCity's
     * `ConfigDatIdx = { client, server }` has always had. What separates them is
     * the field register and nothing else: `client_view_build` hands the client
     * encoder the `native` keys plus the `param:N` projections, and the server
     * band takes the fields with a `server = opcode:` row.
     *
     * A record that exists only at rank 1 is therefore written for the first
     * time. That is what `configs/<rev>/all.enum` has been missing: the 32 enums the
     * server allocated from base 5995 (ids 5995..6026) and nothing ever encoded.
     * This comment said "seven" for as long as there were seven; the count is
     * measured now rather than remembered.
     */
    memset(&merged, 0, sizeof(merged));
    merged.keys = type->keys;
    merged.fields = cp_ctx_fields(ctx, type_id);
    if( delta )
        cp_records_seed(type_id, &merged);
    for( int i = 0; i < found_count && ok; i++ )
    {
        struct CP_ConfigFile layer;

        /* A file that does not load is every statement in it gone; the pack
         * that skipped it was green while 16,383 npcs lost their fields. */
        if( !cp_records_load(type_id, delta, i, found[i], &layer) )
        {
            fprintf(stderr, "cachepack: %s did not load (see above); refusing the pack\n",
                    found[i]);
            ok = 0;
            break;
        }
        /* Rank 0 is the cache's own record, written whole: every block states
         * every key, so an overlay can never be what hides a dropped field. */
        if( cp_merge_rank_for(i, found[i]) == 0 )
        {
            for( int b = 0; b < layer.count; b++ )
            {
                if( !cp_keys_check_config_full(ctx, type, cp_ctx_fields(ctx, type_id),
                                               &layer.configs[b], layer.configs[b].debugname) )
                    ok = 0;
            }
        }
        if( ok && i > 0 && !cp_tree_names_rev() )
            ok = client_keys_check(ctx, type->name, &merged, &layer, found[i]);
        if( ok )
            ok = cp_merge_add(&merged, &layer, cp_merge_rank_for(i, found[i]), found[i]);
        cp_config_file_free(&layer);
    }
    if( !ok )
    {
        cp_merge_free(&merged);
        return 0;
    }
    if( delta && cp_records_unsafe(type_id) )
    {
        cp_merge_free(&merged);
        delta = 0;
        goto pack_again;
    }
    if( found_count > 1 )
        printf("  %-11s %d record(s), %d overlaid by %d file(s)\n", type->name, merged.count,
               merged.overlaid_count, found_count - 1);

    /* Every record, client keys and server keys alike, before either band is
     * written: a new record (rank 1 only) has no rank 0 to inherit a key from,
     * and a field stated in the other spelling is refused, not guessed at. */
    if( type_id == CP_TYPE_PARAM && server_dir )
        params_defaults_check(ctx, &merged);
    if( !merged_records_check(ctx, type_id, &merged) )
    {
        cp_merge_free(&merged);
        return 0;
    }

    /* Both halves route on the same two files and the same cache id set, so it is
     * read once and handed to both. */
    routing_load(ctx, type_id, &routing);

    if( server_dir && !pack_server_type(ctx, type_id, &merged, &routing, server_dir, stats) )
    {
        routing_free(&routing);
        cp_merge_free(&merged);
        return 0;
    }

    RSCache_RegisterLoad(&fields, ctx->srcdir, type->name);

    /*
     * A pure client (`[sources] client = pure`, CP_Ctx.client_pure), two kinds
     * of record:
     *
     *   - the labelled revision's own (`merged`'s records a rank-0 file first
     *     declared): the block states what the SERVER uses, and the client is
     *     Jagex's, so each is encoded from the merged record as the cache
     *     stated it (pure_revision_view): a client key the cache did not state
     *     is the server's alone (the full `.order` row, cp_order_full_rows), a
     *     param line the cache did not store likewise, and a key the server
     *     deliberately holds at another value takes the cache's from the
     *     declared-differences list (`[sources] client_keys`);
     *   - the world's own (a `*.<type>` file in a folder of the type's client
     *     tables, cp_revconfig.c): encoded as written; one the revision also
     *     states replaces it whole.
     */
    struct CP_MergeSet pure;
    int pure_skipped = 0;
    int revision_count = 0;

    memset(&pure, 0, sizeof(pure));
    if( ctx->client_pure )
    {
        assert(!server_dir);
        pure.keys = type->keys;
        pure.fields = cp_ctx_fields(ctx, type_id);
        if( delta )
            cp_records_seed(type_id, &pure);
        /* The type's other client tables (cp_revconfig.c sets their folders):
         * a record such a table names has its body in a `*.<type>` file of the
         * same folder. Only files directly in a table's folder count, and never
         * a revision file's folder. */
        {
            /* On the heap: CP_PACK_MAX_SOURCES of them is too big a frame. */
            struct CP_ConfigFile* world = calloc(CP_PACK_MAX_SOURCES, sizeof(*world));
            const char** world_path = calloc(CP_PACK_MAX_SOURCES, sizeof(*world_path));
            int world_count = 0;

            assert(world);
            assert(world_path);

            char revision_dir[PATH_MAX];
            int have_revision_dir = dir_real(found[0], revision_dir);

            assert(cp_merge_rank_for(0, found[0]) == 0);
            for( int i = 0; i < found_count && ok; i++ )
            {
                int under = 0;
                char dir[PATH_MAX];

                /* Never a file beside the revision's own records (examine.loc
                 * sits beside the export): those are the revision's. */
                if( cp_merge_rank_for(i, found[i]) == 0 || !dir_real(found[i], dir) ||
                    (have_revision_dir && strcmp(dir, revision_dir) == 0) )
                    continue;
                for( int r = 0; r < ctx->client_root_count && !under; r++ )
                {
                    char root[PATH_MAX];

                    under = realpath(ctx->client_roots[r], root) && strcmp(root, dir) == 0;
                }
                if( !under )
                    continue;
                if( !cp_records_load(type_id, delta, i, found[i], &world[world_count]) )
                {
                    fprintf(stderr, "cachepack: %s did not load (see above); refusing the pack\n",
                            found[i]);
                    ok = 0;
                    break;
                }
                world_path[world_count++] = found[i];
            }
            for( int w = 0; w < world_count; w++ )
            {
                /* A world record is its client section; its server params (if
                 * any) are in its server file. One that states no `param` line
                 * has no client params: `param=default`, as the export writes. */
                for( int k = 0; ok && k < world[w].count; k++ )
                {
                    struct CP_Config* c = &world[w].configs[k];

                    if( cp_config_get(c, "param") )
                        continue;
                    c->lines = realloc(c->lines, (size_t)(c->count + 1) * sizeof(c->lines[0]));
                    assert(c->lines);
                    c->lines[c->count].key = strdup("param");
                    c->lines[c->count].value = strdup("default");
                    assert(c->lines[c->count].key);
                    assert(c->lines[c->count].value);
                    c->lines[c->count].line_no = 0;
                    c->count++;
                    c->capacity = c->count;
                }
                if( ok )
                {
                    ok = cp_merge_add(&pure, &world[w], 3, world_path[w]);
                    stats->world_records += world[w].count;
                }
                cp_config_file_free(&world[w]);
            }
            free(world);
            free(world_path);
        }
        if( !ok )
        {
            routing_free(&routing);
            cp_merge_free(&pure);
            cp_merge_free(&merged);
            return 0;
        }
    }

    /* One buffer for every record. 64 KB is comfortably past the largest config
     * record in any cache measured (the widest loc is under 2 KB); an encoder that
     * needs more returns 0 rather than overrunning, and that is reported. */
    uint8_t* buffer = malloc(64 * 1024);
    int* client_ids = NULL;
    int client_id_count = 0;
    /* A pure client: the revision's records (from `merged`) first, in their
     * order, then the world's (from `pure`). Otherwise `merged` alone. */
    int total = ctx->client_pure ? merged.count + pure.count : merged.count;

    assert(buffer);

    for( int i = 0; i < total; i++ )
    {
        const struct CP_MergedRecord* rec =
            i < merged.count ? &merged.records[i] : &pure.records[i - merged.count];
        int revision = ctx->client_pure && i < merged.count;
        struct CP_ClientView view;
        int id = 0;
        uint32_t size;

        /* Its lookups of its own type's names are noted against it. */
        cp_records_current(type_id, rec->debugname);
        if( revision )
        {
            /* The revision's records: what a rank-0 file declared, not its
             * `[default]` block (the server's), and not one a world replaces. */
            if( rec->origin_rank != 0 )
                continue;
            /* An organized type: the revision's homes hold the server's own
             * records beside the cache's, every one at rank 0; the cache's
             * are the ones its client.crcs says it holds. */
            if( cp_merge_organized(type_id) )
            {
                int cache_id = cp_name_find(ctx, type_id, rec->debugname);
                int held = cache_id >= 0 ? cp_client_crcs_has(ctx, type_id, cache_id) : 0;

                if( held < 0 )
                {
                    fprintf(stderr,
                            "cachepack: %s is organized (no export in its list) and pack/%s/client.crcs "
                            "does not say which records the cache holds: run `cachepack unpack %s "
                            "<cache> --src <tree> --organized ...`\n",
                            type->name, ctx->rev_name, ctx->rev_name);
                    stats->failed++;
                    continue;
                }
                if( !held )
                    continue;
            }
            if( cp_merge_find(&pure, rec->debugname) )
            {
                stats->world_replaced++;
                continue;
            }
            if( record_is_defaults_block(rec) )
            {
                pure_skipped++;
                continue;
            }
        }
        else if( ctx->client_pure && record_is_defaults_block(rec) )
        {
            pure_skipped++;
            continue;
        }
        else if( !routing_client_member(ctx, type_id, &fields, &routing, rec,
                                        &stats->membership_errors) )
            continue;
        if( !resolve_id(ctx, type_id, rec->debugname, &id) )
        {
            stats->failed++;
            continue;
        }
        if( !client_view_build(ctx, &fields, rec,
                               revision ? CP_VIEW_REVISION : ctx->client_pure ? CP_VIEW_AS_WRITTEN
                                                                             : CP_VIEW_PROJECTED,
                               &view, &projected, &view_errors, 1, &withheld) )
        {
            client_view_free(&view);
            stats->failed++;
            continue;
        }
        if( revision && !pure_revision_view(ctx, type_id, id, rec, &view) )
        {
            client_view_free(&view);
            stats->failed++;
            continue;
        }
        /* Every key the client record has is stated, from whichever layer. A new
         * record (rank 1 only) has no rank 0 to inherit from, so this is where
         * one that left a key out is refused. */
        if( !cp_keys_check_config(ctx, type, &view.config, rec->debugname) )
        {
            client_view_free(&view);
            stats->failed++;
            continue;
        }
        size = type->pack(ctx, id, &view.config, buffer, 64 * 1024);
        client_view_free(&view);
        if( size == 0 )
        {
            fprintf(stderr, "cachepack: %s [%s] failed to encode\n", type->name, rec->debugname);
            stats->failed++;
            continue;
        }
        /* In the order the cache it was unpacked from stored it (cp_order.h),
         * and for a revision's record only what the cache stated. */
        size = cp_order_apply(ctx, type_id, id, buffer, size, 64 * 1024, revision);
        if( size == 0 )
        {
            fprintf(stderr, "cachepack: %s [%s]: not as the cache stated it (above)\n", type->name,
                    rec->debugname);
            stats->failed++;
            continue;
        }
        /* Through cp_client_put: the incremental client pack captures a type's
         * records to compare them with the cache before staging (cp_incremental.c). */
        if( !cp_client_put(edit, config_table, type->config_kind, id, buffer, size) )
        {
            fprintf(stderr, "cachepack: %s [%s] failed to stage\n", type->name, rec->debugname);
            stats->failed++;
            continue;
        }
        stats->records++;
        stats->bytes += (int)size;
        if( revision )
            revision_count++;
        client_ids = realloc(client_ids, (size_t)(client_id_count + 1) * sizeof(int));
        assert(client_ids);
        client_ids[client_id_count++] = id;
    }

    cp_records_current(type_id, NULL);
    free(buffer);
    cp_merge_free(&pure);
    if( pure_skipped )
        printf("  %-11s   pure client: the export's [default] block left to the server\n",
               type->name);
    if( stats->world_records )
        printf("  %-11s   pure client: %d of the world's own record(s), %d replacing the "
               "export's\n",
               type->name, stats->world_records, stats->world_replaced);
    /* The server half of every record, now that the client set is known. */
    if( server_dir && !pack_server_records(ctx, type_id, &merged, server_dir, stats, &routing,
                                           client_ids, client_id_count) )
    {
        free(client_ids);
        routing_free(&routing);
        cp_merge_free(&merged);
        return 0;
    }
    free(client_ids);
    /* The client half's merge is the server half's (cp_server_pack_type merges
     * the same files at the same ranks): kept for it. */
    if( !server_dir )
        merge_stash_put(type_id, found, found_count, delta, &merged);
    else
        cp_merge_free(&merged);
    /* The client-key entries the records not packed again used. */
    if( delta && !server_dir )
        cp_records_replay_hits(ctx, type_id);
    cp_records_type_end(ctx, type_id);

    printf("  %-11s %6d records, %d bytes%s\n", type->name, stats->records, stats->bytes,
           stats->failed ? " (with failures)" : "");
    if( projected )
        printf("  %-11s   %d param(s) projected from the field register\n", type->name,
               projected);
    if( withheld )
        printf("  %-11s   %d server-only param line(s) kept out of client bodies (the server "
               "pack has them)\n",
               type->name, withheld);
    routing_report(type, &fields, &routing);
    routing_free(&routing);
    if( view_errors )
    {
        /* `client = error` is the disposition whose whole purpose is to fail the
         * build rather than let a field vanish into the gap between the two
         * encoders. Honouring it anywhere but here would defeat it. */
        fprintf(stderr, "cachepack: %s: %d line(s) refused (above: a `client = error` field, or a param stated "
                    "as the wrong kind)\n",
                type->name, view_errors);
        return 0;
    }
    return 1;
}

/* ---- one merge for both halves ------------------------------------------------ */

/* A type's merged record set from its client half (pack_type), taken by its
 * server half (cp_server_pack_type) when the walk found the same files: the
 * same files merged at the same ranks in the same order are the same set,
 * and merging all.loc again was a third of the loc type's time. */
static struct
{
    int present;
    uint64_t files;
    /* The planned records alone (cp_records.h): taken only by a half that
     * packs them alone too. */
    int delta;
    struct CP_MergeSet set;
} g_merge_stash[CP_TYPE_COUNT];

static uint64_t
merge_stash_files(
    const char* const* found,
    int found_count)
{
    uint64_t h = 1469598103934665603ull;

    for( int f = 0; f < found_count; f++ )
    {
        for( const char* c = found[f]; *c; c++ )
        {
            h ^= (uint8_t)*c;
            h *= 1099511628211ull;
        }
        h ^= 0xff;
        h *= 1099511628211ull;
    }
    return h ^ (uint64_t)found_count;
}

static void
merge_stash_put(
    enum CP_TypeId type,
    const char* const* found,
    int found_count,
    int delta,
    struct CP_MergeSet* merged)
{
    assert(type >= 0);
    assert(type < CP_TYPE_COUNT);
    if( g_merge_stash[type].present )
        cp_merge_free(&g_merge_stash[type].set);
    g_merge_stash[type].set = *merged;
    g_merge_stash[type].delta = delta;
    g_merge_stash[type].files = merge_stash_files(found, found_count);
    g_merge_stash[type].present = 1;
    memset(merged, 0, sizeof(*merged));
}

static int
merge_stash_take(
    enum CP_TypeId type,
    const char* const* found,
    int found_count,
    int delta,
    struct CP_MergeSet* out)
{
    assert(type >= 0);
    assert(type < CP_TYPE_COUNT);
    if( !g_merge_stash[type].present ||
        g_merge_stash[type].files != merge_stash_files(found, found_count) ||
        g_merge_stash[type].delta != delta )
        return 0;
    *out = g_merge_stash[type].set;
    memset(&g_merge_stash[type], 0, sizeof(g_merge_stash[type]));
    return 1;
}

void
cp_merge_stash_free(void)
{
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        if( g_merge_stash[t].present )
            cp_merge_free(&g_merge_stash[t].set);
        memset(&g_merge_stash[t], 0, sizeof(g_merge_stash[t]));
    }
}

int
cp_client_pack_type(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    struct RSCache_Dat2Edit* edit,
    int config_table,
    int* out_records,
    int* out_failed)
{
    struct CP_PackStats stats;
    int ok;

    assert(ctx);
    assert(edit);
    assert(out_records);
    assert(out_failed);
    /* The client half alone: no server dir, so pack_type writes no band. */
    ok = pack_type(ctx, type_id, edit, config_table, NULL, &stats);
    *out_records = stats.records;
    *out_failed = stats.failed + stats.membership_errors;
    return ok;
}

int
cp_pack_run(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel,
    const char* base_cache_dir,
    const char* out_cache_dir)
{
    if( base_cache_dir )
    {
        printf("Copying %s -> %s\n", base_cache_dir, out_cache_dir);
        if( tool_copy_cache_dir(base_cache_dir, out_cache_dir) != 0 )
        {
            fprintf(stderr, "cachepack: failed to copy the base cache\n");
            return 0;
        }
    }
    else
    {
        /*
         * No --base: build the cache out of the content tree alone.
         *
         * The write path never needed a donor cache -- WriteArchive creates the
         * .dat2 and each .idxN on demand, and the commit builds a reference
         * table for every table it touches. Only the open needed a file to
         * already be there, which is what this creates. What lands is then
         * exactly what the tree states, with none of a base cache's untouched
         * records carried along.
         */
        printf("Creating %s (no --base: packing the tree alone)\n", out_cache_dir);
        if( !tool_dat2_create(out_cache_dir) )
            return 0;
    }

    if( !tool_dat2_open(out_cache_dir, &ctx->profile, &ctx->cache) )
        return 0;
    ctx->cache_open = true;

    int config_table = RSCache_Dat2DiskTableId(ctx->cache.disk, RSCACHE_DAT2_TABLE_CONFIGS);
    if( config_table == RSCACHE_DAT2_DISK_TABLE_ABSENT )
    {
        fprintf(stderr, "cachepack: the target cache has no config table\n");
        return 0;
    }

    struct RSCache_Dat2Edit* edit = RSCache_Dat2EditNew(ctx->cache.disk);
    if( !edit )
        return 0;

    /*
     * One list of files for the whole run: what the tree revision's lists name
     * (cp_walk_content), ranked as its build ranks them. Before organize the
     * export `configs/<rev>/all.<type>` is rank 0 and the server sections in
     * feature files sit over it, in another grammar (`hitpoints=`,
     * `respawnrate=`) that the field register routes to the server pack; once
     * a type is organized every record is whole in its home and the dump.
     */
    if( !cp_walk_content(ctx) )
        return 0;
    cp_constants_load(ctx);

    /*
     * The server pack is rebuilt from nothing on every run, so it is cleared
     * before the first type rather than per type — a type whose records all lost
     * their server fields must end up with no archives, not with yesterday's.
     */
    char server_dir[1200];
    cp_server_dir(ctx, server_dir, sizeof(server_dir));
    server_pack_clear(server_dir);
    if( !sel->all )
        printf("Note: --types restricts the server pack too; %s will hold only the "
               "selected types\n",
               server_dir);

    /*
     * The param types, before the type loop and not lazily.
     *
     * The register packs `loc` and `npc` before `param`, so a record stating
     * `param=death_drop,bones` is encoded while the param table would still be
     * empty — and `bones` is only obj 526 because `death_drop` is a `namedobj`.
     */
    printf("Typed %d param(s) from the tree\n", cp_param_types_load(ctx));

    printf("Packing configs from %s\n", ctx->srcdir);
    int total = 0, failed = 0, server_total = 0, membership_errors = 0;
    for( int i = 0; i < CP_TYPE_COUNT; i++ )
    {
        if( !sel->all && !(sel->mask & (1u << i)) )
            continue;
        struct CP_PackStats stats;
        if( !pack_type(ctx, i, edit, config_table, server_dir, &stats) )
        {
            RSCache_Dat2EditFree(edit);
            return 0;
        }
        total += stats.records;
        failed += stats.failed;
        server_total += stats.server_records;
        membership_errors += stats.membership_errors;
    }

    /*
     * After the types, and unconditional on `--types`: `stat` and `category` are
     * not config types, so no selection mask can name them and restricting the
     * config pass has no bearing on whether their names are current.
     */
    if( !pack_server_names(ctx, server_dir) )
    {
        RSCache_Dat2EditFree(edit);
        return 0;
    }

    if( total == 0 )
    {
        fprintf(stderr, "cachepack: nothing to write\n");
        RSCache_Dat2EditFree(edit);
        return 0;
    }

    printf("Committing %d records into %s\n", total, out_cache_dir);
    bool ok = RSCache_Dat2EditCommit(edit, out_cache_dir);
    RSCache_Dat2EditFree(edit);
    if( !ok )
    {
        fprintf(stderr, "cachepack: commit failed\n");
        return 0;
    }
    /* The config table is on disk. Everything after this may safely add to the
     * cache; before it, there is nothing to add to (see CP_Ctx.cache_committed). */
    ctx->cache_committed = true;

    printf("Done. %d records written, %d failed, %d unknown keys, %d unresolved names.\n", total,
           failed, ctx->warn_unknown_key, ctx->warn_unresolved_name);
    if( server_total )
        printf("Server pack: %d record(s) in %s\n", server_total, server_dir);
    else
        printf("Server pack: nothing declared — no fields/<type>.ini states a "
               "`server = opcode:...` row for a record the tree carries\n");
    if( membership_errors )
        printf("Membership: %d record(s) are routed by a statement the tree does not make "
               "(docs/PACK_ENTITY_SPLIT_PLAN.md §2 cells (a) and (c))\n",
               membership_errors);
    /* A failure here is a record the target cache still holds in its old form, not
     * a corrupt one — but the caller should know the pack was partial. A membership
     * error is not a partial write at all: the bytes are what the tree asked for
     * and the tree is what is wrong, which is still not a success. */
    if( !cp_defaults_verdict(ctx) )
        return 0;
    if( failed == 0 && membership_errors == 0 && ctx->warn_unresolved_name == 0 && sel->all &&
        !cp_server_stamp_write(ctx, server_dir) )
        return 0;
    return failed == 0 && membership_errors == 0;
}

/*
 * The server half alone (`pack --server-only`).
 *
 * A full pack copies the base cache and emits 116,450 archives, which is too
 * heavy to run on every build — it was OOM-killed the first time a test bar ran
 * it that way. The server pack needs none of that: `pack_server_type` reads the
 * merged text and the name packs and never opens a cache, so the band the boot
 * depends on can be refreshed in the build the way `torirsserver-scripts` refreshes
 * the script pack.
 *
 * The bar for this mode is byte-identity: the bands it writes must be exactly
 * the bands a full `pack` writes, which holds because both run the same walk,
 * the same merge and the same `pack_server_type` — this function is the merge
 * loop of `pack_type` minus the client encoder.
 */
struct MissingReport
{
    const char* type;
    const char* record;
    const char* file;
};

static void
missing_print(
    void* user,
    const char* key,
    const char* marker)
{
    const struct MissingReport* report = user;

    printf("%s\t%s\t%s\t%s\t%s\n", report->type, report->record, report->file, key, marker);
}

int
cp_missing_run(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel)
{
    struct CP_ConfigLine* lines = NULL;
    int capacity = 0;
    int total = 0;
    int ok = 1;

    assert(ctx);
    assert(sel);
    if( !cp_walk_content(ctx) )
        return 0;
    for( int t = 0; t < CP_TYPE_COUNT && ok; t++ )
    {
        const struct CP_Type* type = cp_type((enum CP_TypeId)t);
        const char* found[CP_PACK_MAX_SOURCES];
        struct CP_MergeSet merged;
        int found_count;

        if( !sel->all && !(sel->mask & (1u << t)) )
            continue;
        found_count = cp_walk_find(&ctx->walk, type->name, found, CP_PACK_MAX_SOURCES);
        memset(&merged, 0, sizeof(merged));
        merged.keys = type->keys;
        merged.fields = cp_ctx_fields(ctx, (enum CP_TypeId)t);
        for( int f = 0; f < found_count && ok; f++ )
        {
            struct CP_ConfigFile layer;

            if( !cp_config_file_load(&layer, found[f]) )
                continue;
            ok = cp_merge_add(&merged, &layer, cp_merge_rank_for(f, found[f]), found[f]);
            cp_config_file_free(&layer);
        }
        for( int r = 0; r < merged.count && ok; r++ )
        {
            const struct CP_MergedRecord* rec = &merged.records[r];
            struct MissingReport report = { type->name, rec->debugname,
                                            rec->count ? rec->lines[0].origin : "-" };
            struct CP_Config view;

            if( rec->count > capacity )
            {
                capacity = rec->count * 2;
                lines = realloc(lines, (size_t)capacity * sizeof(*lines));
                assert(lines);
            }
            for( int i = 0; i < rec->count; i++ )
            {
                lines[i].key = rec->lines[i].key;
                lines[i].value = rec->lines[i].value;
                lines[i].line_no = 0;
            }
            memset(&view, 0, sizeof(view));
            view.debugname = rec->debugname;
            view.lines = lines;
            view.count = rec->count;
            total += cp_keys_missing(ctx, type, cp_ctx_fields(ctx, (enum CP_TypeId)t), &view,
                                     missing_print, &report);
        }
        cp_merge_free(&merged);
    }
    free(lines);
    fprintf(stderr, "cachepack: %d missing key(s)\n", total);
    return ok;
}

/*
 * One config type's half of the server pack: merge every file of the type, check
 * the records, and write the type's bands and client encodings into
 * `server_dir`. Returns 1 when it wrote, 0 when the type has nothing to write
 * (no band and no client codec, or no files), -1 on failure. The incremental
 * build (cp_incremental.c) runs this per type and reuses what it wrote.
 */
int
cp_server_pack_type(
    struct CP_Ctx* ctx,
    enum CP_TypeId i,
    const char* server_dir,
    int* server_total,
    int* membership_errors)
{
    const struct CP_Type* type = cp_type(i);
    const char* found[CP_PACK_MAX_SOURCES];
    int found_count;
    struct CP_MergeSet merged;
    struct RSCache_Register fields;
    struct CP_Routing routing;
    struct CP_PackStats stats;
    int ok = 1;

    assert(ctx);
    assert(server_dir);
    assert(server_total);
    assert(membership_errors);
    /*
     * Every type the client codec can encode, band or not: the server reads
     * each record's client body from this pack too (`pack_server_records`),
     * so a type with no `server = opcode:` row still has a half here. The
     * merge's record checks are therefore this mode's contract as much as
     * the full pack's.
     */
    RSCache_RegisterLoad(&fields, ctx->srcdir, type->name);
    if( !type->pack && fields.band_count <= 0 )
        return 0;
    found_count = cp_walk_find(&ctx->walk, type->name, found, CP_PACK_MAX_SOURCES);
    if( found_count <= 0 )
        return 0;

    int delta = cp_records_type_begin(ctx, i, found, found_count, 0);
    int merge_count;

server_again:
    memset(&merged, 0, sizeof(merged));
    merged.keys = type->keys;
    merged.fields = cp_ctx_fields(ctx, (enum CP_TypeId)i);
    memset(&stats, 0, sizeof(stats));
    merge_count = found_count;
    /* The client half merged these files already in this run: its merge,
     * and the files noted as read here too (a following build's units). */
    if( merge_stash_take(i, found, found_count, delta, &merged) )
    {
        for( int f = 0; f < found_count; f++ )
            cp_track_note(CP_READ_FILE, found[f]);
        merge_count = 0;
    }
    else if( delta )
        cp_records_seed(i, &merged);
    for( int f = 0; f < merge_count && ok; f++ )
    {
        struct CP_ConfigFile layer;

        /* As the full pack: a file that does not load fails the type. */
        if( !cp_records_load(i, delta, f, found[f], &layer) )
        {
            fprintf(stderr, "cachepack: %s did not load (see above); refusing the pack\n",
                    found[f]);
            ok = 0;
            break;
        }
        ok = cp_merge_add(&merged, &layer, cp_merge_rank_for(f, found[f]), found[f]);
        cp_config_file_free(&layer);
    }
    if( ok && delta && cp_records_unsafe(i) )
    {
        cp_merge_free(&merged);
        delta = 0;
        goto server_again;
    }
    /* The records not gathered again that leave a field to a default. */
    if( ok && delta )
        cp_records_replay_defaults(ctx, i);
    /*
     * The same gate the full pack runs, from the same files. No cache is
     * opened here, and the server side never asks for one: `<ns>.server` names
     * the entities with a server half, and whether the client cache also holds
     * them is the *client* question. That is what keeps the two modes writing
     * the same bands.
     */
    /* The same record checks the full pack runs: a server band is written
     * from records that state every key, client and server, in one
     * spelling, or not at all. */
    ok = ok && merged_records_check(ctx, (enum CP_TypeId)i, &merged);
    if( ok && i == CP_TYPE_PARAM )
        params_defaults_check(ctx, &merged);
    routing_load(ctx, i, &routing);
    if( !ok ||
        (fields.band_count > 0 &&
         !pack_server_type(ctx, i, &merged, &routing, server_dir, &stats)) ||
        (type->pack &&
         !pack_server_records(ctx, i, &merged, server_dir, &stats, &routing, NULL, 0)) )
    {
        routing_free(&routing);
        cp_merge_free(&merged);
        return -1;
    }
    routing_report_server(type, &routing);
    *membership_errors += stats.membership_errors;
    routing_free(&routing);
    cp_merge_free(&merged);
    cp_records_type_end(ctx, i);
    *server_total += stats.server_records;
    return 1;
}

int
cp_server_pack_names(
    struct CP_Ctx* ctx,
    const char* server_dir)
{
    return pack_server_names(ctx, server_dir);
}

int
cp_pack_server_run(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel)
{
    char server_dir[1200];
    int server_total = 0;

    if( !cp_walk_content(ctx) )
        return 0;
    cp_constants_load(ctx);

    /* As `cp_pack_run`: a `param=` value is read through its param's declared
     * type (`param=param_2509,yes` is a boolean only because param_2509 says
     * so), and without the table every typed value read as a bare int -- so
     * this mode did not write the bands a full pack writes. */
    printf("Typed %d param(s) from the tree\n", cp_param_types_load(ctx));

    cp_server_dir(ctx, server_dir, sizeof(server_dir));
    /* Every type: the incremental build (cp_incremental.c), which reuses the
     * types whose files and lookups did not move and writes the same bytes a
     * full build would. --types is the old direct path. */
    if( sel->all )
        return cp_pack_server_incremental(ctx, server_dir);
    if( sel->all && server_pack_fresh(ctx, server_dir) )
    {
        printf("Server pack at %s is up to date with its tree (--force rewrites it)\n",
               server_dir);
        return 1;
    }
    server_pack_clear(server_dir);
    if( !sel->all )
        printf("Note: --types restricts the server pack too; %s will hold only the "
               "selected types\n",
               server_dir);

    printf("Packing the server bands from %s\n", ctx->srcdir);
    int membership_errors = 0;
    for( int i = 0; i < CP_TYPE_COUNT; i++ )
    {
        if( !sel->all && !(sel->mask & (1u << i)) )
            continue;
        if( cp_server_pack_type(ctx, (enum CP_TypeId)i, server_dir, &server_total,
                                &membership_errors) < 0 )
            return 0;
    }

    if( !pack_server_names(ctx, server_dir) )
        return 0;

    printf("Server pack: %d record(s) in %s, %d unresolved names\n", server_total, server_dir,
           ctx->warn_unresolved_name);
    /*
     * An unresolved name is a failure, not a note.
     *
     * It used to `return 1` regardless, so `make torirsserver-servpack` was green with
     * a band that had silently dropped whatever did not resolve — and the dropped
     * field reads back as *absent*, which the param-defaults path answers with the
     * declared default. That is triage §13 bar 1 one layer below the config
     * loader: the tree said something, the pack quietly said nothing, and no exit
     * status anywhere disagreed.
     *
     * The count is zero today. It was 1 before `[default]` stopped being counted
     * as a nameless record, which is the only reason this could not be turned on
     * until now.
     */
    if( membership_errors )
        printf("Membership: %d record(s) state a server field pack/<rev>/<ns>.server does not "
               "claim (docs/PACK_ENTITY_SPLIT_PLAN.md §2 cell (a))\n",
               membership_errors);
    /* Stamped only when the pack is whole and clean: a partial (--types) or
     * failed pack is never one the server may boot. */
    if( !cp_defaults_verdict(ctx) )
        return 0;
    if( ctx->warn_unresolved_name != 0 || membership_errors != 0 || !sel->all )
        return ctx->warn_unresolved_name == 0 && membership_errors == 0;
    return cp_server_stamp_write(ctx, server_dir);
}

/* ---- the membership seed -------------------------------------------------- */

/*
 * `cachepack membership` — write down, once, the routing a namespace would get
 * if it stated none.
 *
 * Step 1 of docs/PACK_ENTITY_SPLIT_PLAN.md §4: *emit, do not enforce*. Its value
 * is that the files were produced by the gates themselves — `record_is_client`
 * and `server_band_build` — rather than by a rule someone wrote down a second
 * time. Step 2 turned on the checks that hold them against provenance and against
 * the id bases; step 3 made the packer route on them, and could then assert the
 * packed cache was byte-identical, which is only a meaningful assertion because
 * the seed came from the gates.
 *
 * It is still exactly the right seed now that routing has moved, and for the same
 * reason: those two gates are what the packer falls back to for a record no file
 * names, so seeding a namespace from them and then enforcing the result is a
 * fixed point. Re-seeding a file that already exists is refused, so this can
 * never restate a decision someone has since changed.
 *
 * ## The two gates give two answers, and both are recorded
 *
 * The packer decides each side separately and the decisions are not complements:
 *
 *   client   `record_is_client` — provenance plus one boolean per type.
 *   server   `server_band_build` != 0 — *field presence*, which is why npc writes 2,199
 *            bands off 42 authored blocks: 2,158 cache npcs carry
 *            `param=attackrate` and `fields/npc.ini` declares that a server field.
 *
 * `<ns>.server` is the union of "the client gate refused it" and "the server gate
 * accepted it", because both are the packer saying the record has a server half.
 * The plan's §2 is explicit that the two files *overlap rather than partition* —
 * an npc is a cache record on the client and twenty server fields in the band —
 * so a record appearing in both is the normal case and not a contradiction.
 *
 * ## A subset, not a roster
 *
 * `<ns>.client` lists only records the *tree adds*. Restating every cache record
 * would mean 143,435 lines that duplicate `configs/<rev>/all.<ns>.compack` line for
 * line, and two files that must agree by hand is the failure
 * `content_register.h` catalogues three times. A record the machine export
 * states is a cache record by construction; the membership files cover exactly
 * the population where that construction says nothing, which is also exactly the
 * population provenance routes silently today.
 *
 * ## What gets a file
 *
 * A namespace where either gate has something to say. Twelve of the twenty
 * config types have no `server/scripts` file at all and no server band, so their
 * two files would both be empty — and forty files of noise would make the
 * absence of a file mean nothing. Both files of a pair are written even when one
 * is empty, so "npc adds nothing to the client" is stated rather than missing.
 */

/** The seeder's per-type counters, so the report can distinguish the two gates. */
struct CP_MembershipTally
{
    int client;
    int server_refused_by_client_gate;
    int server_by_band;
};

/**
 * Seed one type's pair from the merged record set. Returns 0 on failure.
 *
 * `fields` is loaded by the caller because both gates need it and the register
 * is read once per type.
 */
static int
membership_seed_type(
    struct CP_Ctx* ctx,
    const struct CP_MergeSet* merged,
    const struct RSCache_Register* fields,
    struct CP_Membership* client,
    struct CP_Membership* server,
    struct CP_MembershipTally* tally)
{
    struct CP_FieldTally* discard = calloc(RSCACHE_REGISTER_MAX, sizeof(*discard));

    assert(discard);
    for( int r = 0; r < merged->count; r++ )
    {
        const struct CP_MergedRecord* rec = &merged->records[r];
        struct RSCache_BandRecord record;

        /* Not an entity, so not a membership candidate on either side — see
         * `record_is_defaults_block`. Both gates would otherwise name it, and
         * the routing gate now reads these files, so a `[default]` line in one
         * would be a permanent unclaimed record rather than a harmless one. */
        if( record_is_defaults_block(rec) )
            continue;

        if( record_is_client(rec, fields) )
        {
            /*
             * Only the records the tree adds. A rank-0 record is in the client
             * cache because it *is* a cache record, and `configs/<rev>/all.<ns>` says
             * so already.
             */
            if( rec->origin_rank > 0 )
            {
                if( cp_membership_add(client, rec->debugname) < 0 )
                {
                    free(discard);
                    return 0;
                }
                tally->client++;
            }
        }
        else
        {
            if( cp_membership_add(server, rec->debugname) < 0 )
            {
                free(discard);
                return 0;
            }
            tally->server_refused_by_client_gate++;
        }

        /*
         * The band gate, asked exactly as `pack_server_type` asks it. The tally
         * is thrown away: an unresolved value is reported by the writer, and
         * reporting it twice would suggest two failures.
         */
        if( fields->band_count > 0 && server_band_build(ctx, fields, rec, discard, &record) > 0 &&
            band_server_only_fields(fields, &record) > 0 )
        {
            int added = cp_membership_add(server, rec->debugname);

            if( added < 0 )
            {
                free(discard);
                return 0;
            }
            if( added )
                tally->server_by_band++;
        }
    }
    free(discard);
    return 1;
}

/**
 * The header a seeded file carries.
 *
 * Written once, then owned by whoever edits the file. Parameterised rather than
 * per-namespace prose, because a header that had to be written twenty times
 * would be twenty things to keep in step — the same argument the field register
 * makes for having no built-in defaults.
 */
static int
membership_write_header(
    struct CP_Membership* set,
    const char* ns,
    enum CP_MembershipSide side)
{
    char text[2400];
    const char* half = side == CP_MEMBERSHIP_SERVER ? "server" : "client";

    snprintf(
        text, sizeof(text),
        "// Which `%s` entities have a %s half.\n"
        "//\n"
        "// Names, never ids. The id comes from `configs/all.%s.compack`, the member\n"
        "// index both sides share — ids and names stay in one namespace per data type\n"
        "// and only membership is split. An id here would be a second id authority, and\n"
        "// an id has nothing to resolve against and so cannot fail to resolve\n"
        "// (docs/LOSTCITY_PORT_TRIAGE.md §13 bar 5).\n"
        "//\n"
        "// A **subset** of that namespace, not a roster: it lists only records the tree\n"
        "// adds. A record `configs/all.%s` states is a cache record by construction, and\n"
        "// restating all of them here would be a second copy of the index that has to\n"
        "// agree with the first by hand.\n"
        "//\n"
        "// The two files overlap rather than partition. \"In the server pack\" means \"has\n"
        "// a server half\", not \"is exclusively ours\": an npc is a cache record on the\n"
        "// client and a band of server fields at the same time.\n"
        "//\n"
        "// Authored. `content.ini` declares `membership = authored` for this namespace;\n"
        "// nothing regenerates the file. `cachepack membership` creates only files that\n"
        "// do not exist and never replaces one; `unpack` and `verify` never open one.\n"
        "//\n"
        "// **`cachepack pack` routes on it** — docs/PACK_ENTITY_SPLIT_PLAN.md §4 step 3.\n"
        "// A record gets a server band only if `%s.server` names it, and reaches the\n"
        "// client cache only if `%s.client` names it or the base cache already holds its\n"
        "// id. Taking a name out of a file takes the record off that side; if the record\n"
        "// still states a field the register routes there, the pack fails rather than\n"
        "// dropping it silently (§2 cell (a)). The seed came from the gates this\n"
        "// replaced, so turning the routing on changed no packed byte.\n"
        "\n",
        ns, half, ns, ns, ns, ns);

    set->preamble = malloc(strlen(text) + 1);
    if( !set->preamble )
        return 0;
    memcpy(set->preamble, text, strlen(text) + 1);
    return 1;
}

/**
 * Write one file, and read it straight back.
 *
 * The read-back is not ceremony: this format's whole job is to be re-read by
 * step 2 and step 3, and a writer checked only by its own author is the failure
 * `3rd/rscache` answers everywhere else with a byte-exact round trip. Cheap
 * here — the largest file is 2,200 lines.
 */
static int
membership_commit(
    const struct CP_Membership* set,
    const char* srcdir,
    int* out_written)
{
    char path[1200];
    struct CP_Membership back;
    int ok = 1;

    tree_membership_path(path, sizeof(path), srcdir, set->ns, set->side);

    {
        FILE* probe = fopen(path, "rb");

        if( probe )
        {
            fclose(probe);
            /*
             * Never replaced. A membership file is authored the moment it
             * exists, and this tool has no way to tell a line someone moved
             * from a line it wrote itself — a merge would need that
             * distinction and it does not exist on disk.
             */
            printf("  %-11s %-6s already exists — left alone\n", set->ns,
                   cp_membership_side_name(set->side));
            return 1;
        }
    }
    if( !cp_register_membership_is_authored(set->ns) )
    {
        fprintf(stderr, "cachepack: %s declares its membership generated; refusing to seed it\n",
                set->ns);
        return 0;
    }
    if( !cp_membership_save(set, path) )
        return 0;

    if( !cp_membership_load(&back, path, set->ns, set->side, 0) )
        return 0;
    if( back.count != set->count || back.malformed || back.duplicates )
        ok = 0;
    for( int i = 0; ok && i < set->count; i++ )
    {
        if( !cp_membership_has(&back, set->names[i]) )
            ok = 0;
    }
    cp_membership_free(&back);
    if( !ok )
    {
        fprintf(stderr, "cachepack: %s does not read back as it was written\n", path);
        return 0;
    }

    printf("  %-11s %-6s %5d name(s) -> %s\n", set->ns, cp_membership_side_name(set->side),
           set->count, path);
    (*out_written)++;
    return 1;
}

int
cp_membership_emit(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel)
{
    int written = 0;
    int skipped_types = 0;
    int unmergeable = 0;

    if( !cp_walk_content(ctx) )
        return 0;
    cp_constants_load(ctx);

    /* Before the type loop for the same reason `cp_pack_run` does it: a record
     * stating `param=death_drop,bones` needs the param's declared type before
     * the value can be resolved, and the band gate resolves values. */
    printf("Typed %d param(s) from the tree\n", cp_param_types_load(ctx));
    printf("Seeding membership from %s\n", ctx->srcdir);

    for( int i = 0; i < CP_TYPE_COUNT; i++ )
    {
        const struct CP_Type* type = cp_type(i);
        const char* found[CP_PACK_MAX_SOURCES];
        int found_count;
        struct CP_MergeSet merged;
        struct RSCache_Register fields;
        struct CP_Membership client;
        struct CP_Membership server;
        struct CP_MembershipTally tally;
        int ok = 1;

        if( !sel->all && !(sel->mask & (1u << i)) )
            continue;
        found_count = cp_walk_find(&ctx->walk, type->name, found, CP_PACK_MAX_SOURCES);
        if( found_count <= 0 )
            continue;

        memset(&merged, 0, sizeof(merged));
        merged.keys = type->keys;
        merged.fields = cp_ctx_fields(ctx, (enum CP_TypeId)i);
        memset(&tally, 0, sizeof(tally));
        for( int f = 0; f < found_count && ok; f++ )
        {
            struct CP_ConfigFile layer;

            if( !cp_config_file_load(&layer, found[f]) )
                continue;
            ok = cp_merge_add(&merged, &layer, cp_merge_rank_for(f, found[f]), found[f]);
            cp_config_file_free(&layer);
        }
        if( !ok )
        {
            /*
             * Reported, not fatal, and this is the honest place to say it: the
             * packer has no routing answer for a type whose authored layer will
             * not merge, so there is nothing to write down. `dbrow` and
             * `dbtable` are that case today (docs/DBTABLES.md), and they are the
             * types §5 of the plan expects the split to earn most on — so the
             * gap is worth a line rather than a silent absence.
             */
            fprintf(stderr,
                    "cachepack: %s: the authored layer does not merge, so the packer has no "
                    "routing answer to record — no membership seeded\n",
                    type->name);
            cp_merge_free(&merged);
            unmergeable++;
            continue;
        }

        RSCache_RegisterLoad(&fields, ctx->srcdir, type->name);
        cp_membership_init(&client, type->name, CP_MEMBERSHIP_CLIENT);
        cp_membership_init(&server, type->name, CP_MEMBERSHIP_SERVER);
        ok = membership_seed_type(ctx, &merged, &fields, &client, &server, &tally);
        cp_merge_free(&merged);

        if( ok && client.count == 0 && server.count == 0 )
        {
            /* Nothing to state. The absence of a pair is then a fact — every
             * record in this namespace is the cache's — rather than noise. */
            skipped_types++;
        }
        else if( ok )
        {
            printf("  %-11s client gate: %d added record(s) to the client, %d refused; "
                   "band gate: %d further record(s)\n",
                   type->name, tally.client, tally.server_refused_by_client_gate,
                   tally.server_by_band);
            ok = membership_write_header(&client, type->name, CP_MEMBERSHIP_CLIENT) &&
                 membership_write_header(&server, type->name, CP_MEMBERSHIP_SERVER) &&
                 membership_commit(&client, ctx->srcdir, &written) &&
                 membership_commit(&server, ctx->srcdir, &written);
        }
        cp_membership_free(&client);
        cp_membership_free(&server);
        if( !ok )
            return 0;
    }

    printf("Membership: %d file(s) written, %d namespace(s) had nothing to state", written,
           skipped_types);
    if( unmergeable )
        printf(", %d could not be merged", unmergeable);
    printf("\n");
    printf("`cachepack pack` routes on these files (docs/PACK_ENTITY_SPLIT_PLAN.md §4 step\n"
           "3), so a namespace seeded here now packs the way it packed before it was\n"
           "seeded — that is what the seed is for. Read what was written before relying\n"
           "on it: a seed records today's answer, not a decision anyone made.\n");
    return 1;
}

/* ---- the membership check, half one: against provenance ------------------ */

/*
 * `cachepack membership --check-only` — hold `pack/<rev>/<ns>.client` / `.server`
 * against the *other* statement of the same fact.
 *
 * Step 2 of docs/PACK_ENTITY_SPLIT_PLAN.md §4: *check, do not enforce*. §3.3
 * names two agreement checks and this is the first of them — membership against
 * provenance. The second, membership against the id range, is not here: its
 * authority is `server_base`, which lives in `src/content/content_register.c` and
 * is overlaid by `content.ini`, and cachepack deliberately links nothing from
 * `src/` (`cp_register.h`). It runs in `ToriRSServer_Pack`, which holds that register
 * and the base cache already. One check per tool, each where its fact is.
 *
 * This check does not route anything, and it is not what enforces membership —
 * `pack` does that, from the same files (see the entity-gate section). The two
 * are deliberately separate: this one has the merge's `origin_rank` and can ask
 * whether a *file* agrees with where a block was authored, which is a question
 * about the tree rather than about the cache being built.
 *
 * ## What "provenance" is, exactly
 *
 * Two bits per merged record, and neither is derivable from the other:
 *
 *   `origin_rank`  which layer first declared the block. 0 means the machine
 *                  export from the cache states it, so the record is the
 *                  cache's by construction (§8.2's substrate rule).
 *   `overlaid`     whether any layer above rank 0 contributed a key. A cache
 *                  record with an authored overlay has `origin_rank == 0` and
 *                  `overlaid == 1`, and it is a different thing from both a pure
 *                  cache record and a record the tree invents.
 *
 * "Has a rank-1 block" is the union: the tree wrote something about this entity.
 *
 * ## Why most of this counts rather than errors
 *
 * The routing being checked is *today's*, which the files were seeded from, so a
 * disagreement here is a statement about the tree rather than about the seed. Two
 * populations are large, legitimate and known (§8.5): npc's server bands built
 * off cache-exported `param=attackrate` rows, and the authored overlays in
 * namespaces that declare no server band at all. Erroring on either would make
 * this gate red permanently and teach nobody anything — §2's cell (b) argument,
 * one layer down. They are counted, named and printed.
 *
 * What errors is the population that cannot be explained by any gate: a name no
 * config layer states, a name in `.server` that neither provenance nor the band
 * gate would have put there, and §2's cell (c) — a record the tree invents and
 * neither file claims. All three are zero on this tree, which is what makes them
 * usable as errors.
 */

/** One namespace's verdict. Every field is a population, not a boolean, because
 *  the interesting answers here are all counts. */
struct CP_MembershipVerdict
{
    /* `.server`, against provenance */
    int server_listed;
    int server_unknown;       /**< no config layer states this name — ERROR */
    int server_no_gate;       /**< no authored block and no server band — ERROR */
    int server_band_only;     /**< no authored block; the band gate accepts it */
    int server_authored;      /**< agreed: the tree wrote a block for it */
    /* `.client`, against provenance */
    int client_listed;
    int client_unknown;       /**< no config layer states this name — ERROR */
    int client_refused;       /**< the live client gate refuses it — ERROR */
    int client_cache_record;  /**< rank 0 states it; the file says the tree adds it */
    int client_authored;      /**< agreed */
    /* records neither file names */
    int server_by_alloc;      /**< claimed by pack/<rev>/<ns>.alloc — the allocation is the membership */
    int unclaimed_new;        /**< rank-1-only and in neither file — ERROR, cell (c) */
    int unclaimed_overlay;    /**< an authored overlay on a cache record, unclaimed */
    int unclaimed_unrouted;   /**< ...and it states a field that reaches neither side */
    /**
     * Records — claimed or not — stating a field the register routes nowhere.
     *
     * Not a membership disagreement and not counted as one. It is here because
     * this is the pass that already has the merge and the register open, and
     * because the number is the reason `<ns>.server` cannot yet be the whole
     * answer: a field with no client disposition and no band opcode is a server
     * half that no packed file carries, so no membership statement about the
     * entity could route it anywhere. §2's cell (a)/(b) work, one layer down,
     * and it belongs to step 4.
     */
    int unrouted_records;
};

/**
 * Does this record state, at rank 1, a field the register routes nowhere?
 *
 * `client = drop` with no `server = opcode:` row means the value reaches neither
 * the cache nor the band: the packer reads it, drops it, and the only reader left
 * is `torirs_server_content.c`'s parse of the same text. That is a **real server half
 * with no artifact**, and it is what separates the two kinds of unclaimed
 * overlay — a `param=` row on an obj is routed and merely unstated, while
 * `protect=` on a varp is a fact no packed file carries at all.
 *
 * Asked of the rank-1 lines only. A rank-0 line stating such a field would be the
 * machine export inventing one, which cannot happen: the export writes back the
 * keys the decoder produced.
 *
 * **Two spellings, because the tree uses both.** `varp` states the field as its
 * own key (`protect=no`); `obj` states it inside a param row
 * (`param=levelrequire,attack,60`), which is how a *repeatable* field is written
 * in a grammar whose native slot holds two of them. `merged_value` already reads
 * both for the band writer — the name is everything up to the first comma — and
 * this uses that same rule rather than a second one. Reading only the bare key
 * form made `obj`'s 1,257 requirement lines look absent, which is exactly the
 * silence this check exists to break.
 */
static int
overlay_states_unrouted_field(
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec,
    const char** out_key)
{
    for( int i = 0; i < rec->count; i++ )
    {
        const struct RSCache_RegisterField* field;

        if( rec->lines[i].rank == 0 )
            continue;
        field = cp_register_find(fields, rec->lines[i].key);
        if( !field && strcmp(rec->lines[i].key, "param") == 0 )
        {
            const char* value = rec->lines[i].value;
            const char* comma = strchr(value, ',');
            size_t n = comma ? (size_t)(comma - value) : strlen(value);
            char name[48];

            if( n >= sizeof(name) )
                continue;
            memcpy(name, value, n);
            name[n] = 0;
            field = cp_register_find(fields, name);
        }
        if( !field || field->client != RSCACHE_REGISTER_CLIENT_DROP || field->opcode != 0 )
            continue;
        if( out_key )
            *out_key = field->name;
        return 1;
    }
    return 0;
}

/**
 * Which declared band fields a record states, for the report.
 *
 * `server_band_build` answers *whether* a record has a server half; when the
 * answer is "yes, and nothing authored it", the useful next question is which
 * field said so — `attackrate` and `hitpoints` are very different findings. Read
 * through `merged_value`, so a field projected into `param=` is found the same
 * way the band writer finds it.
 */
static void
band_fields_stated(
    const struct RSCache_Register* fields,
    const struct CP_MergedRecord* rec,
    int* counts)
{
    for( int f = 0; f < fields->band_count; f++ )
    {
        char scratch[512];

        if( merged_value(rec, &fields->entries[f], scratch, sizeof(scratch)) )
            counts[f]++;
    }
}

static int
membership_check_type(
    struct CP_Ctx* ctx,
    const struct CP_Type* type,
    const struct CP_MergeSet* merged,
    const struct RSCache_Register* fields,
    const struct CP_Membership* client,
    const struct CP_Membership* server,
    struct CP_MembershipVerdict* v,
    int* band_field_counts,
    int* errors)
{
    struct CP_FieldTally* discard = calloc(RSCACHE_REGISTER_MAX, sizeof(*discard));

    assert(discard);
    v->server_listed = server->count;
    v->client_listed = client->count;

    for( int i = 0; i < server->count; i++ )
    {
        const char* name = server->names[i];
        const struct CP_MergedRecord* rec = cp_merge_find(merged, name);
        struct RSCache_BandRecord record;
        int has_band;

        if( !rec )
        {
            cp_warn(ctx, &v->server_unknown,
                    "%s.server names `%s`, and no config layer states it — the "
                    "name resolves to no record",
                    type->name, name);
            (*errors)++;
            continue;
        }
        if( rec->origin_rank > 0 || rec->overlaid )
        {
            v->server_authored++;
            continue;
        }
        has_band =
            fields->band_count > 0 && server_band_build(ctx, fields, rec, discard, &record) > 0 &&
            band_server_only_fields(fields, &record) > 0;
        if( has_band )
        {
            v->server_band_only++;
            band_fields_stated(fields, rec, band_field_counts);
            continue;
        }
        cp_warn(ctx, &v->server_no_gate,
                "%s.server names `%s`, and the tree states nothing for it: no "
                "block under server/scripts and no field fields/%s.ini routes to the band",
                type->name, name, type->name);
        (*errors)++;
    }

    for( int i = 0; i < client->count; i++ )
    {
        const char* name = client->names[i];
        const struct CP_MergedRecord* rec = cp_merge_find(merged, name);

        if( !rec )
        {
            cp_warn(ctx, &v->client_unknown,
                    "%s.client names `%s`, and no config layer states it — the "
                    "name resolves to no record",
                    type->name, name);
            (*errors)++;
            continue;
        }
        if( !record_is_client(rec, fields) )
        {
            cp_warn(ctx, &v->client_refused,
                    "%s.client names `%s`, and the packer's client gate refuses "
                    "it — `records = client` is not stated in fields/%s.ini",
                    type->name, name, type->name);
            (*errors)++;
            continue;
        }
        if( rec->origin_rank == 0 )
        {
            cp_warn(ctx, &v->client_cache_record,
                    "%s.client names `%s`, which configs/<rev>/all.%s already states — a "
                    "membership file lists the records the tree *adds*",
                    type->name, name, type->name);
            continue;
        }
        v->client_authored++;
    }

    /*
     * The other direction, and the one the files cannot state by being read: a
     * record the tree wrote something about that neither file names. §2's cell
     * (c) is the rank-1-*only* half of it — a record nothing claims — and it is
     * an error. An authored overlay on a cache record is not: the cache claims
     * the client half, so the only unstated fact is whether the overlay has a
     * server half, and in a namespace with no band there is nothing to state.
     */
    for( int r = 0; r < merged->count; r++ )
    {
        const struct CP_MergedRecord* rec = &merged->records[r];

        if( rec->origin_rank == 0 && !rec->overlaid )
            continue;
        if( overlay_states_unrouted_field(fields, rec, NULL) )
            v->unrouted_records++;
        /* The seeder skips it, so demanding that a file name it would be this
         * check disagreeing with the tool it is checking. */
        if( record_is_defaults_block(rec) )
            continue;
        if( cp_membership_has(client, rec->debugname) ||
            cp_membership_has(server, rec->debugname) )
            continue;
        if( cp_name_find_alloc(ctx, (enum CP_TypeId)cp_type_by_name(type->name),
                               rec->debugname) >= 0 )
        {
            /* The allocation ledger claims it — the same clause the routing
             * gate applies. A roster line would restate the ledger by hand. */
            v->server_by_alloc++;
            continue;
        }
        if( rec->origin_rank > 0 )
        {
            cp_warn(ctx, &v->unclaimed_new,
                    "%s [%s] is stated only under server/scripts and appears in neither "
                    "%s.client nor %s.server — nothing claims it",
                    type->name, rec->debugname, type->name, type->name);
            (*errors)++;
            continue;
        }
        {
            const char* unrouted = NULL;

            if( overlay_states_unrouted_field(fields, rec, &unrouted) )
            {
                cp_warn(ctx, &v->unclaimed_unrouted,
                        "%s [%s] states `%s`, which fields/%s.ini routes to neither side, "
                        "and appears in neither %s.client nor %s.server",
                        type->name, rec->debugname, unrouted, type->name, type->name,
                        type->name);
                continue;
            }
        }
        cp_warn(ctx, &v->unclaimed_overlay,
                "%s [%s] carries an authored overlay and appears in neither "
                "%s.client nor %s.server",
                type->name, rec->debugname, type->name, type->name);
    }

    free(discard);
    return 1;
}

int
cp_membership_check(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel)
{
    int errors = 0;
    int pairs = 0;
    int nopair_overlay_types = 0;
    int total_band_only = 0;
    int total_unclaimed_overlay = 0;
    int total_unrouted = 0;

    if( !cp_walk_content(ctx) )
        return 0;
    cp_constants_load(ctx);

    printf("Typed %d param(s) from the tree\n", cp_param_types_load(ctx));
    printf("Checking membership against provenance in %s\n", ctx->srcdir);

    for( int i = 0; i < CP_TYPE_COUNT; i++ )
    {
        const struct CP_Type* type = cp_type(i);
        const char* found[CP_PACK_MAX_SOURCES];
        int found_count;
        struct CP_MergeSet merged;
        struct RSCache_Register fields;
        struct CP_Membership client;
        struct CP_Membership server;
        struct CP_MembershipVerdict v;
        int band_field_counts[RSCACHE_REGISTER_MAX];
        char path[1200];
        int ok = 1;

        if( !sel->all && !(sel->mask & (1u << i)) )
            continue;

        memset(&v, 0, sizeof(v));
        memset(band_field_counts, 0, sizeof(band_field_counts));
        /* `cp_membership_load` initialises, including for a missing file, so an
         * absent pair reads as two empty sets rather than as an error. */
        tree_membership_path(path, sizeof(path), ctx->srcdir, type->name, CP_MEMBERSHIP_CLIENT);
        ok = cp_membership_load(&client, path, type->name, CP_MEMBERSHIP_CLIENT, 1);
        tree_membership_path(path, sizeof(path), ctx->srcdir, type->name, CP_MEMBERSHIP_SERVER);
        ok = ok && cp_membership_load(&server, path, type->name, CP_MEMBERSHIP_SERVER, 1);
        if( !ok )
        {
            fprintf(stderr, "cachepack: %s: a membership file exists and cannot be read\n",
                    type->name);
            cp_membership_free(&client);
            cp_membership_free(&server);
            return 0;
        }
        if( client.malformed || server.malformed || client.duplicates || server.duplicates )
        {
            /*
             * A line that is neither prose nor a name, or a name stated twice.
             * Both are silent thinning of an authored file — the reader has to
             * choose, and a reader that chooses is a reader that can be wrong —
             * so they fail here rather than being carried into the routing.
             */
            fprintf(stderr,
                    "cachepack: %s: membership files hold %d unreadable line(s) and %d "
                    "duplicate name(s)\n",
                    type->name, client.malformed + server.malformed,
                    client.duplicates + server.duplicates);
            errors++;
        }

        found_count = cp_walk_find(&ctx->walk, type->name, found, CP_PACK_MAX_SOURCES);
        if( found_count <= 0 )
        {
            if( client.count || server.count )
            {
                fprintf(stderr,
                        "cachepack: %s: membership is stated for %d name(s) and the tree "
                        "carries no %s file at all\n",
                        type->name, client.count + server.count, type->name);
                errors++;
            }
            cp_membership_free(&client);
            cp_membership_free(&server);
            continue;
        }

        memset(&merged, 0, sizeof(merged));
        merged.keys = type->keys;
        merged.fields = cp_ctx_fields(ctx, (enum CP_TypeId)i);
        for( int f = 0; f < found_count && ok; f++ )
        {
            struct CP_ConfigFile layer;

            if( !cp_config_file_load(&layer, found[f]) )
                continue;
            ok = cp_merge_add(&merged, &layer, cp_merge_rank_for(f, found[f]), found[f]);
            cp_config_file_free(&layer);
        }
        if( !ok )
        {
            /* Same answer the seeder gives, and for the same reason: a type whose
             * authored layer will not merge has no routing to disagree with.
             * Reported so the absence stays visible (docs/DBTABLES.md). */
            fprintf(stderr,
                    "cachepack: %s: the authored layer does not merge, so there is no "
                    "routing to check membership against\n",
                    type->name);
            cp_merge_free(&merged);
            cp_membership_free(&client);
            cp_membership_free(&server);
            continue;
        }

        RSCache_RegisterLoad(&fields, ctx->srcdir, type->name);

        if( client.count == 0 && server.count == 0 )
        {
            /*
             * No pair, which §8.3 says means "every record in this namespace is
             * the cache's". Held to it: an authored record in a namespace that
             * states no membership is exactly the fact the absence denies. A
             * rank-1-*only* record here is cell (c) and errors; an overlay is
             * counted, because `obj`'s 857 of them are real and their server half
             * has no band to be routed through yet (§8.5 finding 3).
             */
            int overlays = 0;
            int unrouted = 0;
            int invented = 0;
            int alloc_claimed = 0;
            const char* unrouted_key = NULL;

            for( int r = 0; r < merged.count; r++ )
            {
                if( merged.records[r].origin_rank > 0 )
                {
                    /* The allocation ledger claims it, so the absence of a pair
                     * is not an absence of a statement — see the routing gate's
                     * alloc clause. */
                    if( cp_name_find_alloc(ctx, (enum CP_TypeId)i,
                                           merged.records[r].debugname) >= 0 )
                        alloc_claimed++;
                    else
                        invented++;
                }
                else if( merged.records[r].overlaid )
                {
                    overlays++;
                    if( overlay_states_unrouted_field(&fields, &merged.records[r],
                                                      &unrouted_key) )
                        unrouted++;
                }
            }
            if( alloc_claimed )
                printf("  %-11s no membership pair; %d record(s) named by %s.names\n",
                       type->name, alloc_claimed, type->name);
            if( invented )
            {
                fprintf(stderr,
                        "cachepack: %s: %d record(s) exist only under server/scripts and "
                        "the namespace states no membership at all\n",
                        type->name, invented);
                errors += invented;
            }
            if( overlays )
            {
                printf("  %-11s no membership pair, and %d record(s) carry an authored "
                       "overlay",
                       type->name, overlays);
                if( unrouted )
                    printf(" (%d state `%s`, which fields/%s.ini routes to neither side)",
                           unrouted, unrouted_key ? unrouted_key : "?", type->name);
                printf("\n");
                nopair_overlay_types++;
                total_unclaimed_overlay += overlays;
                total_unrouted += unrouted;
            }
            cp_merge_free(&merged);
            cp_membership_free(&client);
            cp_membership_free(&server);
            continue;
        }

        pairs++;
        ok = membership_check_type(ctx, type, &merged, &fields, &client, &server, &v,
                                   band_field_counts, &errors);
        cp_merge_free(&merged);

        if( ok )
        {
            printf("  %-11s server %d listed = %d authored + %d band-only%s; "
                   "client %d listed = %d authored%s\n",
                   type->name, v.server_listed, v.server_authored, v.server_band_only,
                   v.server_unknown || v.server_no_gate ? " (+ disagreements)" : "",
                   v.client_listed, v.client_authored,
                   v.client_unknown || v.client_refused || v.client_cache_record
                       ? " (+ disagreements)"
                       : "");
            if( v.server_band_only )
            {
                /* Named fields, not just a count: "2,158 npcs have a server half"
                 * is a number, and "because the cache states their attackrate" is
                 * the finding. */
                printf("  %-11s   %d server name(s) have no authored block; their band "
                       "comes from cache-exported values:",
                       type->name, v.server_band_only);
                for( int f = 0; f < fields.band_count; f++ )
                {
                    if( band_field_counts[f] )
                        printf(" %s=%d", fields.entries[f].name, band_field_counts[f]);
                }
                printf("\n");
                total_band_only += v.server_band_only;
            }
            if( v.client_cache_record )
                printf("  %-11s   %d client name(s) are records configs/<rev>/all.%s already "
                       "states\n",
                       type->name, v.client_cache_record, type->name);
            if( v.server_by_alloc )
                printf("  %-11s   %d record(s) named by neither file and claimed by "
                       "%s.names\n",
                       type->name, v.server_by_alloc, type->name);
            if( v.unclaimed_overlay )
            {
                printf("  %-11s   %d authored overlay(s) named by neither file, every "
                       "stated field routed\n",
                       type->name, v.unclaimed_overlay);
                total_unclaimed_overlay += v.unclaimed_overlay;
            }
            if( v.unclaimed_unrouted )
                total_unclaimed_overlay += v.unclaimed_unrouted;
            if( v.unrouted_records )
            {
                printf("  %-11s   %d record(s) state a field fields/%s.ini routes to "
                       "neither side (%d of them named by no membership file)\n",
                       type->name, v.unrouted_records, type->name, v.unclaimed_unrouted);
                total_unrouted += v.unrouted_records;
            }
        }
        cp_membership_free(&client);
        cp_membership_free(&server);
        if( !ok )
            return 0;
    }

    printf("Membership vs provenance: %d namespace(s) with a pair, %d disagreement(s) that "
           "no gate explains\n",
           pairs, errors);
    printf("  %d server name(s) across all namespaces have a band and no authored block\n",
           total_band_only);
    printf("  %d authored record(s) are named by no membership file (%d namespace(s) have "
           "no pair at all)\n  %d record(s) state a field their register routes to "
           "neither side — no membership statement can route one\n",
           total_unclaimed_overlay, nopair_overlay_types, total_unrouted);
    /*
     * This said "routing is unchanged" while step 2 was the head of the
     * migration. Step 3 landed and it stopped being true: `pack` routes on
     * these files now, and the check's job changed with it — from a preview of
     * a switch nobody had thrown into a standing second source, held against
     * the provenance the gate no longer asks.
     */
    printf("`cachepack pack` routes on these files "
           "(docs/PACK_ENTITY_SPLIT_PLAN.md §4 step 3); this check holds them "
           "against the provenance the gate no longer asks.\n");
    return errors == 0;
}

/* ---- verify -------------------------------------------------------------- */

/*
 * The standing bar for every codec in this library: decode a record, write it back,
 * and compare. Here the trip is longer — record -> text -> record — so it measures
 * the text layer as well as the codecs.
 *
 * Two columns, for the same reason the library's own round-trip suite reports two:
 * a mismatch at *identical length* is a re-encoding (opcode order, or an aliased
 * opcode collapsed to its lowest spelling), while a mismatch at a different length
 * is a field that did not survive. High same-length with low exact is expected and
 * harmless; low both is a loss worth chasing.
 */
int
cp_verify_run(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel,
    const char* digest_dir)
{
    printf("Seeding names from the cache's gameval table...\n");
    cp_names_seed_from_cache(ctx);
    cp_names_report_coverage(ctx);

    printf("%-11s %8s   %8s %8s %8s   %8s %8s\n", "type", "records", "exact", "same-len",
           "differ", "codec-ex", "lost-here");

    uint8_t* buffer = malloc(64 * 1024);
    if( !buffer )
        return 0;
    uint8_t* codec_buffer = malloc(64 * 1024);
    if( !codec_buffer )
    {
        free(buffer);
        return 0;
    }
    int any_loss = 0;
    int text_regression = 0;

    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        if( !sel->all && !(sel->mask & (1u << t)) )
            continue;
        const struct CP_Type* type = cp_type(t);
        if( type->flags & CP_TYPE_NO_ENCODER )
        {
            printf("%-11s %8s   (decode only)\n", type->name, "-");
            continue;
        }
        cp_codec_fn codec = cp_codec_roundtrip(t);

        /*
         * A per-record digest of the bytes `pack` would write.
         *
         * Captured now, while the packer's output is still a pure function of
         * `configs/<rev>/all.<type>`. Once a server overlay is merged in before encoding,
         * the only way to show that an *unoverlaid* record did not move is to
         * compare against a snapshot taken before the merge existed — a golden
         * captured afterwards proves nothing.
         *
         * Per record, not a whole-cache hash: a whole-cache hash says a byte moved
         * and not which record moved it, and the assertion this feeds is set
         * containment over record ids.
         */
        FILE* digests = NULL;
        if( digest_dir )
        {
            char path[1200];

            snprintf(path, sizeof(path), "%s/%s.digests", digest_dir, type->name);
            digests = fopen(path, "wb");
            if( !digests )
                fprintf(stderr, "cachepack: cannot write %s\n", path);
        }

        struct CP_Group group;
        if( !cp_group_open(ctx, t, &group) )
            continue;

        int records = 0, exact = 0, same_len = 0, differ = 0;
        int codec_exact = 0, lost_here = 0;
        struct CP_Lines lines;
        cp_lines_init(&lines);

        for( int i = 0; i < group.count; i++ )
        {
            int id = group.ids ? group.ids[i] : i;
            int size = 0;
            const uint8_t* record = cp_group_record(&group, i, &size);
            if( !record )
                continue;

            /* The baseline: what the library's own codec manages on this record. */
            int codec_ok = 0;
            if( codec )
            {
                uint32_t cw = codec(ctx, record, size, codec_buffer, 64 * 1024);
                codec_ok = cw == (uint32_t)size && memcmp(codec_buffer, record, (size_t)size) == 0;
                codec_exact += codec_ok;
            }

            cp_lines_clear(&lines);
            if( !type->unpack(ctx, id, record, size, &lines) )
                continue;

            /*
             * Round-trip through the *text*, not through the struct: serialising
             * the lines and parsing them back is what makes this a test of the
             * escaping and the key names rather than only of the codecs.
             */
            size_t text_size = 0;
            char* text = cp_lines_to_string(&lines, cp_name_ensure(ctx, t, id), &text_size);
            if( !text )
                break;

            struct CP_ConfigFile file;
            int parsed = cp_config_file_load_memory(&file, text, text_size, type->name);
            free(text);
            if( !parsed || file.count != 1 )
            {
                if( parsed )
                    cp_config_file_free(&file);
                differ++;
                records++;
                continue;
            }

            uint32_t written = type->pack(ctx, id, &file.configs[0], buffer, 64 * 1024);
            records++;
            if( digests && written )
                fprintf(digests, "%d=%08x\n", id,
                        RSCache_Crc32Buffer(buffer, (size_t)written));
            int text_ok = written == (uint32_t)size &&
                          memcmp(buffer, record, (size_t)size) == 0;
            if( text_ok )
                exact++;
            else if( written == (uint32_t)size )
                same_len++;
            else
                differ++;
            /* The number that matters: a record the codec reproduced and the text
             * did not is this tool's fault, and nothing else in the report
             * distinguishes it from the library's own documented losses. */
            if( codec_ok && !text_ok )
                lost_here++;
            cp_config_file_free(&file);
        }

        if( digests )
            fclose(digests);
        cp_lines_free(&lines);
        cp_group_free(&group);

        printf("%-11s %8d   %8d %8d %8d   %8d %8d%s\n", type->name, records, exact, same_len,
               differ, codec_exact, lost_here, lost_here ? "  <-- text layer" : "");
        if( differ > 0 )
            any_loss = 1;
        if( lost_here > 0 )
            text_regression = 1;
    }

    free(codec_buffer);
    free(buffer);

    if( any_loss )
        printf("\nRecords in the `differ` column changed length: a field did not survive the\n"
               "trip. `same-len` is a re-encoding (opcode order or an aliased opcode) and\n"
               "costs nothing.\n");
    printf("\n`codec-ex` is what the library's own decode->encode manages on the same\n"
           "records, with no text in between; `lost-here` counts records it reproduced\n"
           "byte-exactly and the text did not. That column is the one this tool owns,\n"
           "and it should be zero — everything else is the library's, and measured.\n");

    /* A non-zero lost-here column is a failure of this tool, so it fails the run.
     * The other columns are the library's fidelity and are reported, not judged. */
    return !text_regression;
}
