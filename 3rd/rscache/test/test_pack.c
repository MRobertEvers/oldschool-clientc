/*
 * `pack/<rev>/<ns>.pack` files: comments survive, writes merge, deletion is explicit.
 *
 * Under the one-file-per-namespace model (docs/archive/2026-07/CONTENT_PACK_PLAN.md §3) a pack
 * file is hand-owned *and* machine-written, so every property this suite checks
 * is load-bearing rather than tidy:
 *
 *   round trip   load -> save -> load reproduces the file byte for byte,
 *                comments and blank lines included. Before this existed,
 *                `pack/param.pack` lost all 58 of its header lines to a single
 *                `cachepack unpack`, and that header was the record of which
 *                param-id claims had been checked against a cache and how.
 *   merge        an id on disk that the in-memory pack never heard of survives
 *                the write. This is what lets a tool that only knows about npcs
 *                write `npc.pack` without deleting the names a human added.
 *   tombstones   ...and yet `lc_pack_remove` still removes, because a merging
 *                save that could not delete would make retiring an id
 *                impossible. The two rules only coexist because removal is
 *                recorded rather than inferred from absence.
 *   sparse       `<type>_<id>` filler is omitted (it resolves from the name
 *                alone), *unless* someone wrote a comment on it — a comment
 *                means the id was discussed, and dropping the line loses that.
 *
 * No cache and no content tree are involved: pack files are text, so this runs
 * anywhere and never skips.
 */

#include "rscache_test.h"

#include "lc_pack.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include "tool_posix_compat.h"

/* Not `build/test_pack` — that is the test binary's own path, and mkdir would
 * lose to it. */
#ifndef RSCACHE_TEST_TMP
#define RSCACHE_TEST_TMP "build/pack_fixtures"
#endif

static void
tmp_path(
    char* out,
    size_t out_size,
    const char* leaf)
{
    tool_mkdir(RSCACHE_TEST_TMP);
    snprintf(out, out_size, "%s/%s", RSCACHE_TEST_TMP, leaf);
}

static int
write_file(
    const char* path,
    const char* text)
{
    FILE* file = fopen(path, "wb");
    if( !file )
        return 0;
    fwrite(text, 1, strlen(text), file);
    fclose(file);
    return 1;
}

/** Whole file as a NUL-terminated string, or NULL. Caller frees. */
static char*
read_file(const char* path)
{
    FILE* file = fopen(path, "rb");
    if( !file )
        return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if( size < 0 )
    {
        fclose(file);
        return NULL;
    }
    char* data = malloc((size_t)size + 1);
    if( !data )
    {
        fclose(file);
        return NULL;
    }
    if( size > 0 && fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        free(data);
        fclose(file);
        return NULL;
    }
    data[size] = '\0';
    fclose(file);
    return data;
}

/*
 * The fixture, in canonical form.
 *
 * Canonical means `id=name` with no spaces around the `=` and ids ascending,
 * which is what every pack file in the tree looks like and what the writer
 * emits. Byte-identity is claimed for canonical files: a file written
 * `115 = bankcert`, or with its ids out of order, normalises on the way out, and
 * those are separate (and separately checked) properties.
 *
 * Every comment position the format has appears exactly once here, because the
 * round trip is only a real check if the fixture exercises the anchoring rules —
 * header, blank line, block before an id, trailing note, block after the last
 * id.
 */
static const char* const FIXTURE =
    "// The two params this server invented, and why.\n"
    "//\n"
    "// Checked against cache.osrs239 on 2026-07-29: it defines 0-2633, so\n"
    "// anything at or below 2633 is already spoken for.\n"
    "\n"
    "// The cache already has an attack-rate param; this is not a new one.\n"
    "14=attackrate  // cache: attackrate\n"
    "\n"
    "// Allocated off `max+1`, which is what makes the assignment permanent.\n"
    "2634=npc_hitpoints\n"
    "2635=npc_respawnrate\n"
    "\n"
    "// Nothing below here has been re-checked.\n";

static void
test_round_trip(void)
{
    char path[512];
    char again[512];

    RSCACHE_TEST_GROUP("round trip");
    tmp_path(path, sizeof(path), "roundtrip.pack");
    tmp_path(again, sizeof(again), "roundtrip.out.pack");
    RSCACHE_CHECK(write_file(path, FIXTURE));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "param", 0));
    RSCACHE_CHECK_EQ(pack.malformed, 0);

    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 14), "attackrate");
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 2634), "npc_hitpoints");
    RSCACHE_CHECK_EQ(pack.max, 2636);

    /* The trailing note is readable as text, without the `//` or the padding. */
    RSCACHE_CHECK_STR_EQ(lc_pack_note(&pack, 14), "cache: attackrate");
    RSCACHE_CHECK(lc_pack_note(&pack, 2634) == NULL);

    /* Written to a *different* path, so this is not the merge rule quietly
     * passing the test for the round trip. */
    RSCACHE_CHECK(lc_pack_save(&pack, again));

    char* text = read_file(again);
    RSCACHE_CHECK(text != NULL);
    /* The bar: the file comes back exactly. Before this, `pack/param.pack` lost
     * all 58 of its header lines to one unpack. */
    if( text )
        RSCACHE_CHECK_STR_EQ(text, FIXTURE);
    free(text);

    struct LC_Pack reread;
    RSCACHE_CHECK(lc_pack_load(&reread, again, "param", 0));
    RSCACHE_CHECK_EQ(reread.max, pack.max);
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&reread, 14), "attackrate");
    RSCACHE_CHECK_STR_EQ(lc_pack_note(&reread, 14), "cache: attackrate");
    lc_pack_free(&reread);
    lc_pack_free(&pack);
}

static void
test_sort_keeps_comments_attached(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("sorting");
    tmp_path(path, sizeof(path), "sorted.pack");
    /* Ids descending, each with something written about it. Sorting on write is
     * the engine's own behaviour; the property worth checking is that a comment
     * travels with the id it was written above rather than staying where it was
     * in the file. */
    RSCACHE_CHECK(write_file(path,
                             "// about nine\n"
                             "9=guard\n"
                             "// about three\n"
                             "3=goblin\n"));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "npc", 0));
    RSCACHE_CHECK(lc_pack_save(&pack, path));

    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        /* `// about nine` was the file header (it preceded the first id), so it
         * stays at the top; `// about three` follows id 3 down to its new place. */
        RSCACHE_CHECK_STR_EQ(text, "// about nine\n"
                                   "// about three\n"
                                   "3=goblin\n"
                                   "9=guard\n");
    }
    free(text);
    lc_pack_free(&pack);
}

static void
test_merge_preserves_unknown_ids(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("merge");
    tmp_path(path, sizeof(path), "merge.pack");
    RSCACHE_CHECK(write_file(path,
                             "// header\n"
                             "3=goblin\n"
                             "7=guard  // renamed by this world\n"));

    /* A writer that only knows about id 3 — which is every tool that regenerates
     * one namespace from one source. Nothing here has ever heard of 7. */
    struct LC_Pack pack;
    memset(&pack, 0, sizeof(pack));
    snprintf(pack.type, sizeof(pack.type), "%s", "npc");
    RSCACHE_CHECK(lc_pack_set(&pack, 3, "goblin"));
    RSCACHE_CHECK(lc_pack_save(&pack, path));

    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        RSCACHE_CHECK(strstr(text, "3=goblin\n") != NULL);
        /* The survivor, comment and all. */
        RSCACHE_CHECK(strstr(text, "7=guard  // renamed by this world\n") != NULL);
        RSCACHE_CHECK(strstr(text, "// header\n") != NULL);
    }
    free(text);
    lc_pack_free(&pack);
}

static void
test_removal_is_explicit(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("removal");
    tmp_path(path, sizeof(path), "remove.pack");
    RSCACHE_CHECK(write_file(path,
                             "3=goblin\n"
                             "7=guard\n"));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "npc", 0));
    RSCACHE_CHECK(lc_pack_remove(&pack, 7));
    RSCACHE_CHECK_EQ(pack.removed, 1);
    /* max follows the file, so the next allocation cannot land past the end of
     * what was written. */
    RSCACHE_CHECK_EQ(pack.max, 4);
    RSCACHE_CHECK(lc_pack_save(&pack, path));

    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        RSCACHE_CHECK(strstr(text, "3=goblin\n") != NULL);
        /* Merge must not resurrect it: the removal was recorded, and the whole
         * reason removal is recorded rather than inferred from absence is that
         * absence is what merge is built to repair. */
        RSCACHE_CHECK(strstr(text, "7=") == NULL);
    }
    free(text);
    lc_pack_free(&pack);
}

static void
test_sparse_keeps_commented_filler(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("sparse");
    tmp_path(path, sizeof(path), "sparse.pack");

    struct LC_Pack pack;
    memset(&pack, 0, sizeof(pack));
    snprintf(pack.type, sizeof(pack.type), "%s", "param");
    RSCACHE_CHECK(lc_pack_set(&pack, 1, "param_1"));   /* filler, no comment */
    RSCACHE_CHECK(lc_pack_set(&pack, 2, "param_2"));   /* filler, but discussed */
    RSCACHE_CHECK(lc_pack_set_note(&pack, 2, "unnamed, but the bank reads it"));
    RSCACHE_CHECK(lc_pack_set(&pack, 3, "stabattack")); /* a real name */
    RSCACHE_CHECK(lc_pack_save_sparse(&pack, path));

    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        RSCACHE_CHECK(strstr(text, "1=") == NULL);
        RSCACHE_CHECK(strstr(text, "2=param_2  // unnamed, but the bank reads it\n") != NULL);
        RSCACHE_CHECK(strstr(text, "3=stabattack\n") != NULL);
    }
    free(text);
    lc_pack_free(&pack);
}

static void
test_malformed_lines_are_counted(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("malformed");
    tmp_path(path, sizeof(path), "malformed.pack");
    RSCACHE_CHECK(write_file(path,
                             "3=goblin\n"
                             "this line is neither\n"
                             "=nameless\n"
                             "9=guard\n"));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "npc", 0));
    /* Skipped, as the engine's own loader skips them — but counted, so a pack
     * that is being silently thinned says so. */
    RSCACHE_CHECK_EQ(pack.malformed, 2);
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 3), "goblin");
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 9), "guard");
    lc_pack_free(&pack);
}

static void
test_spacing_normalises(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("spacing");
    tmp_path(path, sizeof(path), "spacing.pack");
    RSCACHE_CHECK(write_file(path, "115 = bankcert\n"));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "varp", 0));
    /* Whitespace around the `=` is not part of the name. It used to be, which
     * made `bankcert` unresolvable in a file that looked correct. */
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 115), "bankcert");
    RSCACHE_CHECK_EQ(lc_pack_find(&pack, "bankcert"), 115);
    RSCACHE_CHECK(lc_pack_save(&pack, path));

    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
        RSCACHE_CHECK_STR_EQ(text, "115=bankcert\n");
    free(text);
    lc_pack_free(&pack);
}

static void
test_hashname_and_hashcode_round_trip(void)
{
    char path[512];
    int code = 0;

    RSCACHE_TEST_GROUP("hash fields");
    tmp_path(path, sizeof(path), "hash.pack");
    RSCACHE_CHECK(write_file(path,
                             "12=bankmain\n"
                             "1703=world_map_element_13_option_1_1703 hashname(\"3338\")  // client\n"
                             "5197=torirs_highlight_tile_on5 hashname(\"-464\")\n"
                             "3338=adventurepath_side_hint_mouseleave hashcode(-123456789)\n"
                             "42=hexed hashcode(0x2a)\n"));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "script", 0));
    RSCACHE_CHECK_EQ(pack.malformed, 0);
    RSCACHE_CHECK(lc_pack_hashname(&pack, 12) == NULL);
    RSCACHE_CHECK(!lc_pack_hashcode(&pack, 12, &code));
    RSCACHE_CHECK_STR_EQ(lc_pack_hashname(&pack, 1703), "3338");
    RSCACHE_CHECK_STR_EQ(lc_pack_note(&pack, 1703), "client");
    RSCACHE_CHECK_STR_EQ(lc_pack_hashname(&pack, 5197), "-464");
    RSCACHE_CHECK(lc_pack_hashcode(&pack, 3338, &code));
    RSCACHE_CHECK_EQ(code, -123456789);
    RSCACHE_CHECK(lc_pack_hashcode(&pack, 42, &code));
    RSCACHE_CHECK_EQ(code, 42);

    RSCACHE_CHECK(lc_pack_save(&pack, path));
    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        RSCACHE_CHECK_STR_EQ(text,
                             "12=bankmain\n"
                             "42=hexed hashcode(42)\n"
                             "1703=world_map_element_13_option_1_1703 hashname(\"3338\")  // client\n"
                             "3338=adventurepath_side_hint_mouseleave hashcode(-123456789)\n"
                             "5197=torirs_highlight_tile_on5 hashname(\"-464\")\n");
    }
    free(text);
    lc_pack_free(&pack);
}

static void
test_hash_both_on_one_line_is_malformed(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("hash both");
    tmp_path(path, sizeof(path), "hash_both.pack");
    RSCACHE_CHECK(write_file(path,
                             "1=ok hashname(\"a\")\n"
                             "2=bad hashname(\"a\") hashcode(1)\n"
                             "3=also hashcode(1) leftover\n"));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "script", 0));
    RSCACHE_CHECK_EQ(pack.malformed, 2);
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 1), "ok");
    RSCACHE_CHECK(lc_pack_name(&pack, 2) == NULL);
    RSCACHE_CHECK(lc_pack_name(&pack, 3) == NULL);
    lc_pack_free(&pack);
}

static void
test_hash_survives_merge_and_rename(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("hash merge");
    tmp_path(path, sizeof(path), "hash_merge.pack");
    RSCACHE_CHECK(write_file(path,
                             "3=goblin hashname(\"3338\")\n"
                             "7=guard hashcode(42)\n"));

    struct LC_Pack pack;
    memset(&pack, 0, sizeof(pack));
    snprintf(pack.type, sizeof(pack.type), "%s", "npc");
    RSCACHE_CHECK(lc_pack_set(&pack, 3, "renamed"));
    RSCACHE_CHECK(lc_pack_save(&pack, path));

    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        /* Rename keeps the hash, the same way it keeps a trailing comment. */
        RSCACHE_CHECK(strstr(text, "3=renamed hashname(\"3338\")\n") != NULL);
        RSCACHE_CHECK(strstr(text, "7=guard hashcode(42)\n") != NULL);
    }
    free(text);
    lc_pack_free(&pack);
}

static void
test_sparse_keeps_hashed_filler(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("hash sparse");
    tmp_path(path, sizeof(path), "hash_sparse.pack");

    struct LC_Pack pack;
    memset(&pack, 0, sizeof(pack));
    snprintf(pack.type, sizeof(pack.type), "%s", "script");
    RSCACHE_CHECK(lc_pack_set(&pack, 1, "script_1"));
    RSCACHE_CHECK(lc_pack_set(&pack, 2, "script_2"));
    RSCACHE_CHECK(lc_pack_set_hashname(&pack, 2, "3338"));
    RSCACHE_CHECK(lc_pack_save_sparse(&pack, path));

    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        RSCACHE_CHECK(strstr(text, "1=") == NULL);
        RSCACHE_CHECK(strstr(text, "2=script_2 hashname(\"3338\")\n") != NULL);
    }
    free(text);
    lc_pack_free(&pack);
}

static void
test_file_field_round_trip(void)
{
    char path[512];

    RSCACHE_TEST_GROUP("file field");
    tmp_path(path, sizeof(path), "file.pack");
    RSCACHE_CHECK(write_file(path,
                             "0=npc_232_head file(\"osrs1/npc/npc_232_head\")\n"
                             "1=npc_206_head\n"
                             "2=toplevel hashname(\"scape main\") file(\"osrs1/interface_548\")  // n\n"
                             "3=bad file(\"/abs\")\n"
                             "4=bad file(\"a/../b\")\n"
                             "5=bad file(\"x\") hashcode(1)\n"
                             "6=bad file(\"\")\n"));

    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "model", 0));
    RSCACHE_CHECK_EQ(pack.malformed, 4);
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 0), "npc_232_head");
    RSCACHE_CHECK_STR_EQ(lc_pack_file(&pack, 0), "osrs1/npc/npc_232_head");
    RSCACHE_CHECK(lc_pack_file(&pack, 1) == NULL);
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 2), "toplevel");
    RSCACHE_CHECK_STR_EQ(lc_pack_hashname(&pack, 2), "scape main");
    RSCACHE_CHECK_STR_EQ(lc_pack_file(&pack, 2), "osrs1/interface_548");
    RSCACHE_CHECK_STR_EQ(lc_pack_note(&pack, 2), "n");

    /* Set one, then save: hash first, file last, the note after. */
    RSCACHE_CHECK(lc_pack_set_file(&pack, 1, "pool/npc_206_head"));
    RSCACHE_CHECK(lc_pack_save(&pack, path));
    char* text = read_file(path);
    RSCACHE_CHECK(text != NULL);
    if( text )
    {
        RSCACHE_CHECK_STR_EQ(text,
                             "0=npc_232_head file(\"osrs1/npc/npc_232_head\")\n"
                             "1=npc_206_head file(\"pool/npc_206_head\")\n"
                             "2=toplevel hashname(\"scape main\") file(\"osrs1/interface_548\")  // n\n");
    }
    free(text);

    /* A rename keeps the file; a removal drops it. */
    RSCACHE_CHECK(lc_pack_set(&pack, 0, "renamed"));
    RSCACHE_CHECK_STR_EQ(lc_pack_file(&pack, 0), "osrs1/npc/npc_232_head");
    RSCACHE_CHECK(lc_pack_remove(&pack, 1));
    RSCACHE_CHECK(lc_pack_file(&pack, 1) == NULL);
    RSCACHE_CHECK(lc_pack_set_file(&pack, 2, NULL));
    RSCACHE_CHECK(lc_pack_file(&pack, 2) == NULL);
    lc_pack_free(&pack);
}

/* ---- sparse ids ---------------------------------------------------------- */

/* Peak resident set so far, in KiB. ru_maxrss is KiB on Linux and bytes on
 * macOS; this is the process's high-water mark, so a delta across a block is
 * an upper bound on what the block itself cost. */
static long
peak_rss_kib(void)
{
    struct rusage usage;
    getrusage(RUSAGE_SELF, &usage);
#if defined(__APPLE__)
    return (long)(usage.ru_maxrss / 1024);
#else
    return (long)usage.ru_maxrss;
#endif
}

#define SPARSE_LOW_COUNT 3000
#define SPARSE_BAND_BASE 0x01000000
#define SPARSE_BAND_COUNT 4000
#define SPARSE_BAND_RUN 3992

/* A run from the band's base, the way the allocator hands them out, then a few
 * a megabyte apart so the walk and the save cross empty stretches. */
static int
sparse_band_id(int k)
{
    if( k < SPARSE_BAND_RUN )
        return SPARSE_BAND_BASE + k;
    return SPARSE_BAND_BASE + (k - SPARSE_BAND_RUN + 1) * 0x100000;
}

/*
 * A pack of ordinary low ids plus a band at 0x01000000 (docs/PACK_REVCONFIG.md,
 * "32-bit ids on the server").
 *
 * The table used to be six arrays indexed by id and grown to the highest one, so
 * one band id cost 0x01000000 slots per column: about 1.6 GB resident for this
 * fixture, and a table per namespace per lane OOM-killed the server pack. The
 * memory a table holds must follow how many names it lists, not how large they
 * are — checked here by the process's peak RSS (getrusage), which the old layout
 * fails by three orders of magnitude, and by the table's own accounting.
 */
static void
test_sparse_band_ids(void)
{
    char path[512];
    char again[512];
    char line[128];
    size_t cap = (size_t)(SPARSE_LOW_COUNT + SPARSE_BAND_COUNT) * 64 + 4096;
    char* text = malloc(cap);
    size_t len = 0;

    RSCACHE_TEST_GROUP("sparse band ids");
    assert(text);
    tmp_path(path, sizeof(path), "sparse_band.pack");
    tmp_path(again, sizeof(again), "sparse_band.out.pack");

    len += (size_t)snprintf(text + len, cap - len, "// Low ids, then the server band.\n\n");
    for( int id = 0; id < SPARSE_LOW_COUNT; id++ )
    {
        if( id == SPARSE_LOW_COUNT / 2 )
            len += (size_t)snprintf(text + len, cap - len, "// Halfway.\n");
        snprintf(line, sizeof(line), id % 100 == 0 ? "%d=low_%d  // every hundredth\n"
                                                   : "%d=low_%d\n",
                 id, id);
        len += (size_t)snprintf(text + len, cap - len, "%s", line);
    }
    len += (size_t)snprintf(text + len, cap - len, "\n// The band starts here.\n");
    for( int k = 0; k < SPARSE_BAND_COUNT; k++ )
    {
        if( k % 500 == 0 )
            snprintf(line, sizeof(line), "%d=band_%d hashcode(%d)\n", sparse_band_id(k), k, -k);
        else if( k % 700 == 0 )
            snprintf(line, sizeof(line), "%d=band_%d file(\"band/b_%d\")\n", sparse_band_id(k),
                     k, k);
        else
            snprintf(line, sizeof(line), "%d=band_%d\n", sparse_band_id(k), k);
        len += (size_t)snprintf(text + len, cap - len, "%s", line);
    }
    len += (size_t)snprintf(text + len, cap - len, "\n// End of the band.\n");
    RSCACHE_CHECK(write_file(path, text));

    long rss_before = peak_rss_kib();
    struct LC_Pack pack;
    RSCACHE_CHECK(lc_pack_load(&pack, path, "npc", 0));
    long rss_after = peak_rss_kib();

    /* The load itself: a few hundred KiB of strings and pages. 64 MiB leaves
     * room for allocator noise and is still 25x under the old cost. */
    RSCACHE_CHECK(rss_after - rss_before < 64 * 1024);
    RSCACHE_CHECK(lc_pack_storage_bytes(&pack) < 1024u * 1024u);
    RSCACHE_CHECK_EQ(pack.count, SPARSE_LOW_COUNT + SPARSE_BAND_COUNT);
    RSCACHE_CHECK_EQ(pack.max, sparse_band_id(SPARSE_BAND_COUNT - 1) + 1);
    RSCACHE_CHECK_EQ(pack.malformed, 0);

    /* By id and by name, at both ends. */
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, 7), "low_7");
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&pack, sparse_band_id(1234)), "band_1234");
    RSCACHE_CHECK(lc_pack_name(&pack, sparse_band_id(SPARSE_BAND_COUNT - 1) - 1) == NULL);
    RSCACHE_CHECK(lc_pack_name(&pack, SPARSE_LOW_COUNT) == NULL);
    RSCACHE_CHECK(lc_pack_name(&pack, -1) == NULL);
    RSCACHE_CHECK(lc_pack_name(&pack, 0x7fffffff) == NULL);
    RSCACHE_CHECK_EQ(lc_pack_find(&pack, "low_2999"), 2999);
    RSCACHE_CHECK_EQ(lc_pack_find(&pack, "band_3999"), sparse_band_id(3999));
    RSCACHE_CHECK_EQ(lc_pack_find(&pack, "band_4000"), -1);
    int code = 1;
    RSCACHE_CHECK(lc_pack_hashcode(&pack, sparse_band_id(500), &code) && code == -500);
    RSCACHE_CHECK_STR_EQ(lc_pack_note(&pack, 300), "every hundredth");
    /* file() is one more field of a band id's entry, not an array by id. */
    RSCACHE_CHECK_STR_EQ(lc_pack_file(&pack, sparse_band_id(700)), "band/b_700");
    RSCACHE_CHECK(lc_pack_file(&pack, sparse_band_id(701)) == NULL);
    RSCACHE_CHECK(lc_pack_file(&pack, sparse_band_id(SPARSE_BAND_COUNT - 1) - 1) == NULL);
    RSCACHE_CHECK(lc_pack_set_file(&pack, sparse_band_id(1401), "band/later"));
    RSCACHE_CHECK_STR_EQ(lc_pack_file(&pack, sparse_band_id(1401)), "band/later");
    RSCACHE_CHECK(lc_pack_set_file(&pack, sparse_band_id(1401), NULL));
    RSCACHE_CHECK(lc_pack_storage_bytes(&pack) < 1024u * 1024u);
    RSCACHE_CHECK_STR_EQ(lc_pack_preceding(&pack, sparse_band_id(0)),
                         "\n// The band starts here.\n");

    /* In order, every listed id once, nothing else. */
    int seen = 0;
    int last = -1;
    int ordered = 1;
    LC_PACK_FOR_EACH(&pack, id)
    {
        int expect = seen < SPARSE_LOW_COUNT ? seen : sparse_band_id(seen - SPARSE_LOW_COUNT);
        ordered &= id > last && id == expect;
        last = id;
        seen++;
    }
    RSCACHE_CHECK(ordered);
    RSCACHE_CHECK_EQ(seen, SPARSE_LOW_COUNT + SPARSE_BAND_COUNT);
    RSCACHE_CHECK_EQ(lc_pack_next(&pack, SPARSE_LOW_COUNT - 1), sparse_band_id(0));
    RSCACHE_CHECK_EQ(lc_pack_next(&pack, sparse_band_id(SPARSE_BAND_COUNT - 1)), -1);

    /* Saved and reloaded byte for byte: the fixture is canonical, so the save
     * is the fixture, and a save of the reload is the save. */
    remove(again);
    RSCACHE_CHECK(lc_pack_save(&pack, again));
    char* saved = read_file(again);
    RSCACHE_CHECK(saved && strcmp(saved, text) == 0);
    struct LC_Pack reread;
    RSCACHE_CHECK(lc_pack_load(&reread, again, "npc", 0));
    RSCACHE_CHECK_EQ(reread.count, pack.count);
    RSCACHE_CHECK_EQ(reread.max, pack.max);
    RSCACHE_CHECK(lc_pack_save(&reread, again));
    char* resaved = read_file(again);
    RSCACHE_CHECK(resaved && saved && strcmp(resaved, saved) == 0);
    RSCACHE_CHECK(peak_rss_kib() - rss_before < 64 * 1024);

    /* Removing the top id lowers max to the next listed id, across the gap. */
    RSCACHE_CHECK(lc_pack_remove(&reread, sparse_band_id(SPARSE_BAND_COUNT - 1)));
    RSCACHE_CHECK_EQ(reread.max, sparse_band_id(SPARSE_BAND_COUNT - 2) + 1);
    for( int k = 0; k < SPARSE_BAND_COUNT - 1; k++ )
        lc_pack_remove(&reread, sparse_band_id(k));
    RSCACHE_CHECK_EQ(reread.max, SPARSE_LOW_COUNT);

    /* Nothing special about the band: the top of the id space is one page.
     * LC_PACK_ID_MAX, not INT32_MAX, so `max` (one past it) is still an int. */
    RSCACHE_CHECK(lc_pack_set(&reread, LC_PACK_ID_MAX, "top"));
    RSCACHE_CHECK(!lc_pack_set(&reread, 0x7fffffff, "past_top"));
    RSCACHE_CHECK_EQ(reread.max, 0x7fffffff);
    RSCACHE_CHECK_STR_EQ(lc_pack_name(&reread, LC_PACK_ID_MAX), "top");
    RSCACHE_CHECK_EQ(lc_pack_find(&reread, "top"), LC_PACK_ID_MAX);
    RSCACHE_CHECK_EQ(lc_pack_next(&reread, SPARSE_LOW_COUNT - 1), LC_PACK_ID_MAX);
    RSCACHE_CHECK_EQ(lc_pack_next(&reread, LC_PACK_ID_MAX), -1);
    RSCACHE_CHECK_EQ(lc_pack_next(&reread, 0x7fffffff), -1);
    RSCACHE_CHECK(lc_pack_storage_bytes(&reread) < 1024u * 1024u);
    RSCACHE_CHECK(peak_rss_kib() - rss_before < 64 * 1024);

    free(resaved);
    free(saved);
    free(text);
    lc_pack_free(&reread);
    lc_pack_free(&pack);
}

int
main(void)
{
    test_round_trip();
    test_sort_keeps_comments_attached();
    test_merge_preserves_unknown_ids();
    test_removal_is_explicit();
    test_sparse_keeps_commented_filler();
    test_malformed_lines_are_counted();
    test_spacing_normalises();
    test_hashname_and_hashcode_round_trip();
    test_hash_both_on_one_line_is_malformed();
    test_hash_survives_merge_and_rename();
    test_sparse_keeps_hashed_filler();
    test_file_field_round_trip();
    test_sparse_band_ids();
    return rscache_test_report("pack");
}
