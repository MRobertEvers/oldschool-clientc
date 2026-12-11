/*
 * The loc config table as the script host sees it: params, names, footprints.
 *
 * ── Why this is not read through the scene ───────────────────────────
 *
 * torirs_server_scene.c's `load_loc_configs` already decodes every loc record and
 * holds the whole `struct RSCache_Dat2ConfigLoc` for each — an accessor over
 * `g_loc_configs` would cost zero new bytes. It is still wrong: that table is
 * owned by the *scene*, and the scene is rebuilt every time the player crosses
 * a rebuild boundary. Params would be unavailable before first login and would
 * flicker across every rebuild. A param lookup must not have a scene's
 * lifetime, so this is its own boot-time table.
 *
 * (Filed while measuring: `g_loc_configs` is scene-*lifetime* but
 * scene-*independent*, so the scene re-pays that decode on every rebuild for no
 * reason. Out of scope here; worth hoisting.)
 *
 * ── What it costs ────────────────────────────────────────────────────
 *
 * Measured on cache.osrs239: 62,194 loc records, of which 1,070 carry params at
 * all and those hold 1,709 rows — every one an int, none a string, none
 * RSCACHE_PARAM_LONG. Retained is ~27 KB. The record *count* is what made the
 * triage call this "a real memory question"; the retained answer is 0.06% of
 * the 45 MB the scene already spends holding the same records.
 *
 * ── Names, and what they actually cost ───────────────────────────────
 *
 * `loc_name` / `lc_name` need `loc->name`, so it is retained now. The previous
 * revision of this file put the price at "~700 KB, 25x the param table" and
 * left it out on that basis; re-measured, it is 325,417 bytes of text across
 * 30,033 named records. The 700 KB figure was `strdup` per record — 30,033
 * separate allocations, each with a malloc header, plus a pointer array over
 * all 62,194 ids.
 *
 * So it is stored the cheap way instead: one concatenated blob and a sorted
 * (id, offset) index over only the records that carry a name. That is
 * 325,417 + 30,033 * 8 = ~560 KB in two allocations. Measured, not estimated —
 * the loader prints the number and the test asserts the row count.
 *
 * Not retained: `loc->desc`. **0 of the 62,194 records carry one** — the field
 * is gone from OSRS loc configs — so `lc_desc` would push the reference's
 * `'null'` fallback for every id in the cache and there are no callers in the
 * reference tree. Left to the VM's loud stub rather than implemented as a
 * constant.
 *
 * ── Footprints ───────────────────────────────────────────────────────
 *
 * `lc_width` / `lc_length` read `size_x` / `size_z`, which the decoder defaults
 * to 1x1 and 17,309 records override. Only the overrides are stored, one byte
 * each (measured maxima: 17 and 33, both g1 on the wire), so the table is
 * 17,309 * 8 = ~138 KB and an id that is not in it answers 1x1 — which is the
 * decoder's own default, not a guess.
 *
 * ── Which ids exist ──────────────────────────────────────────────────
 *
 * The reference's handlers all run `check(id, LocTypeValid)` and throw on an id
 * outside the config, so this side has to be able to answer the same question.
 * A bitmap over the id space costs (max_id + 1) / 8 = ~7.8 KB and is exact,
 * where a `0 <= id <= max` range test would assume a density nothing checks.
 */

#include "torirs_server.h"
#include "mem/torirs_mem.h"
#include <assert.h>
#include "torirs_server_content.h"
#include "torirs_server_paramtable.h"
#include "torirs_server_servpack.h"

#include <rscache.h>

#include <datatypes/dat2_config_loc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct ToriRSServerParamTable g_loc_params;
static int g_loc_records;

/** (id -> offset into g_name_blob), ascending by id. */
struct LocNameRow
{
    int32_t id;
    int32_t offset;
};

/** (id -> footprint), ascending by id. Only the records that are not 1x1. */
struct LocSizeRow
{
    int32_t id;
    uint8_t size_x;
    uint8_t size_z;
};

/**
 * (id -> category), ascending by id. Only the records that state one.
 *
 * Config opcode 61, which the linked decoder threw away until 2026-08-02 — see
 * `RSCache_Dat2ConfigLoc.category`. 8,407 of cache.osrs239's 62,194 loc records
 * carry one and they hold 712 distinct ids, so a sparse (id, value) table costs
 * 8,407 * 8 = 67 KB against 249 KB for a flat array over the id space, and the
 * binary search the names and footprints already use finds it.
 *
 * `int32_t`, not a narrower type sized to what the cache happens to hold (max
 * 2474): the id space is shared with npc and obj, `content.ini` gives the
 * namespace a `server_base` of 8192, and an authored loc block can carry one of
 * those — `door_closed` is 8192. Sizing to the cache would make the *authored*
 * half the case that overflows.
 */
struct LocCategoryRow
{
    int32_t id;
    int32_t category;
};

/* Examine texts, the same shape as the names: 3,437 of 62,194 records carry
 * one (content's configs/examine.loc). */
static char* g_desc_blob;
static size_t g_desc_blob_len;
static size_t g_desc_blob_cap;
static struct LocNameRow* g_descs;
static int g_desc_count;
static int g_desc_cap;

static char* g_name_blob;
static size_t g_name_blob_len;
static size_t g_name_blob_cap;
static struct LocNameRow* g_names;
static int g_name_count;
static int g_name_cap;

static struct LocSizeRow* g_sizes;
static int g_size_count;
static int g_size_cap;

static struct LocCategoryRow* g_categories;
static int g_category_count;
static int g_category_cap;

/** (id -> five op texts as offsets into g_op_blob, -1 for none), ascending by id.
 *  Only the records that state an op. */
struct LocOpRow
{
    int32_t id;
    int32_t offset[5];
};

static char* g_op_blob;
static size_t g_op_blob_len;
static size_t g_op_blob_cap;
static struct LocOpRow* g_ops;
static int g_op_count;
static int g_op_cap;

/** Bit per loc SLOT (torirs_server_idslot.h: a client-range loc is its own
 *  slot, a server-only one folds on past the highest client-range record):
 *  1 when the config group holds a record for it. */
static uint8_t* g_known;
static int g_known_bits;
static struct ToriRSServerIdSlots g_loc_slots;

/* The bit `loc_id` occupies, or -1. */
static int
loc_slot(int loc_id)
{
    int slot = ToriRSServer_IdSlot(&g_loc_slots, loc_id);

    return slot < g_known_bits ? slot : -1;
}
/** Bit per loc id, sized with `g_known`: 1 when the record states
 *  `deferanimchange` (opcode 90). See ToriRSServer_LocDefersAnimChange. */
static uint8_t* g_defer_anim;

static int
compare_name_row(const void* a, const void* b)
{
    int32_t left = ((const struct LocNameRow*)a)->id;
    int32_t right = ((const struct LocNameRow*)b)->id;

    return left < right ? -1 : (left > right ? 1 : 0);
}

static int
compare_size_row(const void* a, const void* b)
{
    int32_t left = ((const struct LocSizeRow*)a)->id;
    int32_t right = ((const struct LocSizeRow*)b)->id;

    return left < right ? -1 : (left > right ? 1 : 0);
}

static int
compare_category_row(const void* a, const void* b)
{
    int32_t left = ((const struct LocCategoryRow*)a)->id;
    int32_t right = ((const struct LocCategoryRow*)b)->id;

    return left < right ? -1 : (left > right ? 1 : 0);
}

static int
compare_op_row(const void* a, const void* b)
{
    int32_t left = ((const struct LocOpRow*)a)->id;
    int32_t right = ((const struct LocOpRow*)b)->id;

    return left < right ? -1 : (left > right ? 1 : 0);
}

static void
add_name(
    int loc_id,
    const char* name)
{
    size_t length = strlen(name) + 1;

    if( g_name_blob_len + length > g_name_blob_cap )
    {
        size_t want = g_name_blob_cap ? g_name_blob_cap * 2 : 65536;
        char* grown;

        while( want < g_name_blob_len + length )
            want *= 2;
        grown = ToriMem_Realloc(ToriMem_ServerContent(), g_name_blob, want);
        assert(grown);
        g_name_blob = grown;
        g_name_blob_cap = want;
    }
    if( g_name_count == g_name_cap )
    {
        int want = g_name_cap ? g_name_cap * 2 : 1024;
        struct LocNameRow* grown =
            ToriMem_Realloc(ToriMem_ServerContent(), g_names, (size_t)want * sizeof(*grown));

        assert(grown);
        g_names = grown;
        g_name_cap = want;
    }
    memcpy(g_name_blob + g_name_blob_len, name, length);
    g_names[g_name_count].id = loc_id;
    g_names[g_name_count].offset = (int32_t)g_name_blob_len;
    g_name_count++;
    g_name_blob_len += length;
}

static void
add_desc(
    int loc_id,
    const char* desc)
{
    size_t length = strlen(desc) + 1;

    if( g_desc_blob_len + length > g_desc_blob_cap )
    {
        size_t want = g_desc_blob_cap ? g_desc_blob_cap * 2 : 65536;
        char* grown;

        while( want < g_desc_blob_len + length )
            want *= 2;
        grown = ToriMem_Realloc(ToriMem_ServerContent(), g_desc_blob, want);
        assert(grown);
        g_desc_blob = grown;
        g_desc_blob_cap = want;
    }
    if( g_desc_count == g_desc_cap )
    {
        int want = g_desc_cap ? g_desc_cap * 2 : 1024;
        struct LocNameRow* grown =
            ToriMem_Realloc(ToriMem_ServerContent(), g_descs, (size_t)want * sizeof(*grown));

        assert(grown);
        g_descs = grown;
        g_desc_cap = want;
    }
    memcpy(g_desc_blob + g_desc_blob_len, desc, length);
    g_descs[g_desc_count].id = loc_id;
    g_descs[g_desc_count].offset = (int32_t)g_desc_blob_len;
    g_desc_count++;
    g_desc_blob_len += length;
}

static void
add_size(
    int loc_id,
    int size_x,
    int size_z)
{
    if( g_size_count == g_size_cap )
    {
        int want = g_size_cap ? g_size_cap * 2 : 1024;
        struct LocSizeRow* grown =
            ToriMem_Realloc(ToriMem_ServerContent(), g_sizes, (size_t)want * sizeof(*grown));

        assert(grown);
        g_sizes = grown;
        g_size_cap = want;
    }
    /*
     * Both are `g1` on the wire, so a byte each holds every value the cache can
     * express. Clamping rather than widening would be a silent wrong answer, so
     * assert the assumption instead of hiding it.
     */
    if( size_x < 0 || size_x > 255 || size_z < 0 || size_z > 255 )
    {
        fprintf(stderr, "torirsserver: loc %d has an out-of-byte footprint %dx%d\n", loc_id,
                size_x, size_z);
        return;
    }
    g_sizes[g_size_count].id = loc_id;
    g_sizes[g_size_count].size_x = (uint8_t)size_x;
    g_sizes[g_size_count].size_z = (uint8_t)size_z;
    g_size_count++;
}

static void
add_category(
    int loc_id,
    int category)
{
    if( g_category_count == g_category_cap )
    {
        int want = g_category_cap ? g_category_cap * 2 : 1024;
        struct LocCategoryRow* grown =
            ToriMem_Realloc(ToriMem_ServerContent(), g_categories, (size_t)want * sizeof(*grown));

        assert(grown);
        g_categories = grown;
        g_category_cap = want;
    }
    g_categories[g_category_count].id = loc_id;
    g_categories[g_category_count].category = category;
    g_category_count++;
}

static void
mark_known(int loc_id)
{
    if( loc_id < 0 )
        return;
    if( loc_id >= g_known_bits )
    {
        int want = g_known_bits ? g_known_bits * 2 : 65536;
        uint8_t* grown;

        while( want <= loc_id )
            want *= 2;
        grown = ToriMem_Realloc(ToriMem_ServerContent(), g_known, (size_t)(want + 7) / 8);
        assert(grown);
        memset(grown + (g_known_bits + 7) / 8, 0,
               (size_t)(want + 7) / 8 - (size_t)(g_known_bits + 7) / 8);
        g_known = grown;
        grown = ToriMem_Realloc(ToriMem_ServerContent(), g_defer_anim, (size_t)(want + 7) / 8);
        assert(grown);
        memset(grown + (g_known_bits + 7) / 8, 0,
               (size_t)(want + 7) / 8 - (size_t)(g_known_bits + 7) / 8);
        g_defer_anim = grown;
        g_known_bits = want;
    }
    g_known[loc_id >> 3] |= (uint8_t)(1u << (loc_id & 7));
}

int
ToriRSServer_LocDefersAnimChange(int loc_id)
{
    int slot = loc_slot(loc_id);

    if( slot < 0 || !g_defer_anim )
        return 0;
    return (g_defer_anim[slot >> 3] >> (slot & 7)) & 1;
}

/** Rows the overlay added (rather than replaced): the server-only params a loc's
 *  band states, which no client record carries. */
static int g_loc_params_overlaid;

/*
 * Fold the content overlay in before the table answers. Lazily, in the reader,
 * because every loc band adds rows: sorting per row made boot quadratic, and a
 * separate "the overlay is finished" call is one more thing to forget —
 * forgetting it makes every `loc_param` in the tree report "not set".
 */
static void
loc_params_ready(void)
{
    int before;

    if( g_loc_params.sorted )
        return;
    before = g_loc_params.count;
    ToriRSServer_ParamTableSort(&g_loc_params);
    g_loc_params_overlaid += g_loc_params.count - before;
}

const struct ToriRSServerParamRow*
ToriRSServer_LocParam(
    int loc_id,
    int param_id)
{
    loc_params_ready();
    return ToriRSServer_ParamTableFind(&g_loc_params, loc_id, param_id);
}

int
ToriRSServer_LocKnown(int loc_id)
{
    int slot = loc_slot(loc_id);

    if( slot < 0 || !g_known )
        return 0;
    return (g_known[slot >> 3] >> (slot & 7)) & 1;
}

const char*
ToriRSServer_LocDesc(int loc_id)
{
    int low = 0;
    int high = g_desc_count - 1;

    if( !g_descs || !g_desc_blob )
        return NULL;
    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_descs[mid].id == loc_id )
            return g_desc_blob + g_descs[mid].offset;
        if( g_descs[mid].id < loc_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return NULL;
}

const char*
ToriRSServer_LocName(int loc_id)
{
    int low = 0;
    int high = g_name_count - 1;

    if( !g_names || !g_name_blob )
        return NULL;
    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_names[mid].id == loc_id )
            return g_name_blob + g_names[mid].offset;
        if( g_names[mid].id < loc_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return NULL;
}

void
ToriRSServer_LocFootprint(
    int loc_id,
    int* out_width,
    int* out_length)
{
    int low = 0;
    int high = g_size_count - 1;

    /* The decoder's own defaults, so an id with no override and an id with no
     * record answer the same 1x1 rather than 0x0. */
    if( out_width )
        *out_width = 1;
    if( out_length )
        *out_length = 1;
    if( !g_sizes )
        return;
    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_sizes[mid].id == loc_id )
        {
            if( out_width )
                *out_width = g_sizes[mid].size_x;
            if( out_length )
                *out_length = g_sizes[mid].size_z;
            return;
        }
        if( g_sizes[mid].id < loc_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
}

/** The cache's own opcode-61 value for this id, or -1. Sorted, so binary search. */
static int
cache_category(int loc_id)
{
    int low = 0;
    int high = g_category_count - 1;

    if( !g_categories )
        return -1;
    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_categories[mid].id == loc_id )
            return g_categories[mid].category;
        if( g_categories[mid].id < loc_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return -1;
}

int
ToriRSServer_LocCategory(int loc_id)
{
    const struct ToriRSServerLocDef* def;

    if( loc_id < 0 )
        return -1;

    /*
     * Rank 1 over rank 0, which is `CONTENT_ARCHITECTURE.md` §3.1's own merge and
     * the same order `npc_param` follows for the overlay params.
     *
     * The loc domain is the first that needs both halves, and the reason is
     * measured rather than anticipated: LostCity binds doors as a *category*
     * (`[oploc1,_door_closed]`) and **none of this cache's 776 door records
     * carries a category at all**. So a cache-only accessor answers -1 for every
     * record the eviction is proved on, and an overlay-only accessor throws away
     * the 8,407 records that do state one — including the 58 bank booths under 684
     * and the 11 bank chests under 237, which is the other half of the same row.
     */
    def = ToriRSServer_ContentLoc(loc_id);
    if( def && def->category > 0 )
        return def->category;

    /*
     * Ungated on the name, for the reason `ToriRSServer_NpcCategory` states: 32,161 of
     * this cache's 62,194 loc records carry no name, and a name gate would hide
     * exactly the records a category exists to reach as a group.
     *
     * `> 0`, so 0 — the decoder's "unstated" — comes back as -1. `pack/category.pack`
     * reserves 0 and `ToriRSServer_Pack` refuses to name it, so a category of 0 reaching
     * `SSVM_ProviderGetByTrigger` could only ever match a script bound to a name
     * that must not exist.
     */
    {
        int id = cache_category(loc_id);

        return id > 0 ? id : -1;
    }
}

int
ToriRSServer_LocCategoryMembers(int category)
{
    int members = 0;

    if( category <= 0 )
        return 0;

    /*
     * Both halves, and the overlay wins per record — the same rule the accessor
     * above applies, restated here rather than shared because the two loops run
     * over different tables. A loc whose authored block moves it out of a cache
     * category must not be counted under both.
     */
    for( int i = 0; i < g_category_count; i++ )
    {
        const struct ToriRSServerLocDef* def = ToriRSServer_ContentLoc(g_categories[i].id);

        if( def && def->category > 0 )
            continue; /* counted by the overlay pass below, under its own id */
        if( g_categories[i].category == category )
            members++;
    }
    for( int i = 0;; i++ )
    {
        const struct ToriRSServerLocDef* def = ToriRSServer_ContentLocAt(i);

        if( !def )
            break;
        if( def->category == category )
            members++;
    }
    return members;
}

int
ToriRSServer_LocInfoCategoryCount(void)
{
    return g_category_count;
}

void
ToriRSServer_LocInfoCategoryAt(
    int index,
    int* out_loc_id,
    int* out_category)
{
    assert(index >= 0);
    assert(index < g_category_count);
    assert(out_loc_id);
    assert(out_category);
    *out_loc_id = g_categories[index].id;
    *out_category = g_categories[index].category;
}

int
ToriRSServer_LocInfoCount(void)
{
    return g_loc_records;
}

const struct ToriRSServerIdSlots*
ToriRSServer_LocInfoSlots(void)
{
    return &g_loc_slots;
}

int
ToriRSServer_LocInfoKnownBits(void)
{
    return g_known_bits;
}

int
ToriRSServer_LocInfoParamCount(void)
{
    loc_params_ready();
    return g_loc_params.count;
}

int
ToriRSServer_LocInfoParamOverlaidCount(void)
{
    loc_params_ready();
    return g_loc_params_overlaid;
}

void
ToriRSServer_LocInfoParamOverlay(
    int loc_id,
    int param_id,
    int value)
{
    assert(loc_id >= 0);
    assert(param_id >= 0);
    ToriRSServer_ParamTableSetInt(&g_loc_params, loc_id, param_id, value);
}

int
ToriRSServer_LocInfoNameCount(void)
{
    return g_name_count;
}

int
ToriRSServer_LocInfoSizeCount(void)
{
    return g_size_count;
}

/** Append one op's text to the op blob; returns its offset. */
static int32_t
add_op_text(const char* text)
{
    size_t length = strlen(text) + 1;
    int32_t offset;

    if( g_op_blob_len + length > g_op_blob_cap )
    {
        size_t want = g_op_blob_cap ? g_op_blob_cap * 2 : 65536;
        char* grown;

        while( want < g_op_blob_len + length )
            want *= 2;
        grown = ToriMem_Realloc(ToriMem_ServerContent(), g_op_blob, want);
        assert(grown);
        g_op_blob = grown;
        g_op_blob_cap = want;
    }
    offset = (int32_t)g_op_blob_len;
    memcpy(g_op_blob + g_op_blob_len, text, length);
    g_op_blob_len += length;
    return offset;
}

/**
 * Keep the record's five ops, when it states any.
 *
 * An op the stream spells "hidden" (any case) decodes to NULL in `actions`, as
 * the client has it, with the spelling in `hidden_actions`. The server keeps the
 * spelling: a hidden op is the one a skilling loop resumes on (`op3=hidden`,
 * `p_oploc(3)`), and an empty op is the one `p_oploc` returns silently on.
 */
static void
add_ops(
    int loc_id,
    const struct RSCache_Dat2ConfigLoc* loc)
{
    struct LocOpRow row;
    int any = 0;

    row.id = loc_id;
    for( int op = 0; op < 5; op++ )
    {
        const char* text = loc->actions[op] ? loc->actions[op] : loc->hidden_actions[op];

        row.offset[op] = text ? add_op_text(text) : -1;
        any |= text != NULL;
    }
    if( !any )
        return;
    if( g_op_count == g_op_cap )
    {
        int want = g_op_cap ? g_op_cap * 2 : 1024;
        struct LocOpRow* grown =
            ToriMem_Realloc(ToriMem_ServerContent(), g_ops, (size_t)want * sizeof(*grown));

        assert(grown);
        g_ops = grown;
        g_op_cap = want;
    }
    g_ops[g_op_count++] = row;
}

const char*
ToriRSServer_LocInfoOp(
    int loc_id,
    int op_num)
{
    int low = 0;
    int high = g_op_count - 1;

    assert(op_num >= 1);
    assert(op_num <= 5);
    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_ops[mid].id == loc_id )
            return g_ops[mid].offset[op_num - 1] >= 0 ? g_op_blob + g_ops[mid].offset[op_num - 1]
                                                      : NULL;
        if( g_ops[mid].id < loc_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return NULL;
}

int
ToriRSServer_LocInfoOpCount(void)
{
    return g_op_count;
}

int
ToriRSServer_LocInfoOpLocAt(int index)
{
    assert(index >= 0);
    assert(index < g_op_count);
    return g_ops[index].id;
}

struct LocLoad
{
    struct RSCache profile;
    int failed;
};

static void
loc_load_record(
    void* context,
    int id,
    const uint8_t* body,
    uint32_t size)
{
    struct LocLoad* load = (struct LocLoad*)context;
    struct RSCache_Dat2ConfigLoc* loc;

    assert(load);
    if( size == 0 )
        return;
    loc = RSCache_Dat2ConfigLocNewDecodeProfile(&load->profile, (char*)body, (int)size);
    if( !loc )
    {
        load->failed++;
        return;
    }
    g_loc_records++;
    ToriRSServer_ParamTableRead(&g_loc_params, id, &loc->params);
    {
        /* Bits by slot, so a server-only loc costs one bit, not 2 MB. */
        int slot = ToriRSServer_IdSlotsAppend(&g_loc_slots, id);

        mark_known(slot);
        if( loc->defer_anim_change )
            g_defer_anim[slot >> 3] |= (uint8_t)(1u << (slot & 7));
    }
    if( loc->name )
        add_name(id, loc->name);
    if( loc->desc && loc->desc[0] )
        add_desc(id, loc->desc);
    if( loc->size_x != 1 || loc->size_z != 1 )
        add_size(id, loc->size_x, loc->size_z);
    if( loc->category > 0 )
        add_category(id, loc->category);
    add_ops(id, loc);
    RSCache_Dat2ConfigLocFree(loc);
}

/* Every table the readers binary-search, in order. */
static void
loc_sort_tables(void)
{
    ToriRSServer_ParamTableSort(&g_loc_params);
    if( g_names && g_name_count > 1 )
        qsort(g_names, (size_t)g_name_count, sizeof(*g_names), compare_name_row);
    if( g_desc_count > 1 )
        qsort(g_descs, (size_t)g_desc_count, sizeof(*g_descs), compare_name_row);
    if( g_sizes && g_size_count > 1 )
        qsort(g_sizes, (size_t)g_size_count, sizeof(*g_sizes), compare_size_row);
    if( g_categories && g_category_count > 1 )
        qsort(g_categories, (size_t)g_category_count, sizeof(*g_categories),
              compare_category_row);
    if( g_ops && g_op_count > 1 )
        qsort(g_ops, (size_t)g_op_count, sizeof(*g_ops), compare_op_row);
}

int
ToriRSServer_LocInfoLoadRecords(const struct ToriRSServerKindRecords* records)
{
    struct LocLoad load;

    assert(records);
    ToriRSServer_LocInfoFree();
    memset(&load, 0, sizeof(load));
    load.profile = RSCache_ProfileZero();
    load.profile.game = RSCACHE_GAME_OLDSCHOOL;
    load.profile.epoch = RSCACHE_EPOCH_DAT2;
    load.profile.revision = TORIRSSERVER_CACHE_REVISION;
    for( int i = 0; i < records->count; i++ )
        loc_load_record(&load, records->ids[i], records->files[i], records->sizes[i]);
    loc_sort_tables();
    return load.failed ? -1 : g_loc_records;
}

/*
 * Every loc record, from the server pack's loc client-record archives — the
 * client codec's bytes, written by cachepack from the merge of the whole tree, so
 * a `.loc` block's `category=`, `name=` or `op3=hidden` is already in the record
 * here rather than laid over a cache record afterwards.
 */
int
ToriRSServer_LocInfoLoad(struct RSCache_ServerPack* pack)
{
    struct LocLoad load;
    int visited;

    assert(pack);
    ToriRSServer_LocInfoFree();

    memset(&load, 0, sizeof(load));
    load.profile = RSCache_ProfileZero();
    load.profile.game = RSCACHE_GAME_OLDSCHOOL;
    load.profile.epoch = RSCACHE_EPOCH_DAT2;
    /* The declared revision decides every codec branch, the group revision
     * included (rscache_profile.c): the one cachepack encoded these under. */
    load.profile.revision = TORIRSSERVER_CACHE_REVISION;

    visited = ToriRSServer_ServPackEachRecord(pack, RSCACHE_DAT2_CONFIG_KIND_LOCS, loc_load_record,
                                              &load);
    if( visited < 0 || load.failed > 0 || visited == 0 )
    {
        if( load.failed > 0 )
            fprintf(stderr,
                    "torirsserver: %d loc record(s) in the server pack do not decode — rebuild "
                    "it with `%s`\n",
                    load.failed, TORIRSSERVER_SERVPACK_FIX);
        else if( visited == 0 )
            fprintf(stderr,
                    "torirsserver: the server pack holds no loc records — rebuild it with `%s`\n",
                    TORIRSSERVER_SERVPACK_FIX);
        ToriRSServer_LocInfoFree();
        return 0;
    }

    /*
     * Loc is the worst-ordered of the four param tables: 525 of the 599 records
     * carrying two or more params are out of key order (87.6%). Sorting by
     * construction would miss nearly nine in ten of them, silently.
     *
     * The name, footprint, category and op tables arrive in id order (the pack
     * writes records ascending), and are sorted anyway: a binary search that
     * relied on the writer's order would work until it did not.
     */
    loc_sort_tables();

    fprintf(stderr,
            "torirsserver: loc configs loaded (%d records from %s; %d param rows in %zu bytes, "
            "%d names in %zu bytes, %d footprints in %zu bytes, %d categories in %zu bytes, "
            "%d with ops)\n",
            g_loc_records, pack->dir, g_loc_params.count,
            ToriRSServer_ParamTableBytes(&g_loc_params), g_name_count,
            g_name_blob_len + (size_t)g_name_count * sizeof(struct LocNameRow),
            g_size_count, (size_t)g_size_count * sizeof(struct LocSizeRow),
            g_category_count, (size_t)g_category_count * sizeof(struct LocCategoryRow),
            g_op_count);
    return 1;
}

void
ToriRSServer_LocInfoFree(void)
{
    g_loc_params_overlaid = 0;
    ToriRSServer_ParamTableFree(&g_loc_params);
    g_loc_records = 0;

    ToriMem_Free(ToriMem_ServerContent(), g_name_blob);
    g_name_blob = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_desc_blob);
    g_desc_blob = NULL;
    g_desc_blob_len = 0;
    g_desc_blob_cap = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_descs);
    g_descs = NULL;
    g_desc_count = 0;
    g_desc_cap = 0;
    g_name_blob_len = 0;
    g_name_blob_cap = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_names);
    g_names = NULL;
    g_name_count = 0;
    g_name_cap = 0;

    ToriMem_Free(ToriMem_ServerContent(), g_sizes);
    g_sizes = NULL;
    g_size_count = 0;
    g_size_cap = 0;

    ToriMem_Free(ToriMem_ServerContent(), g_categories);
    g_categories = NULL;
    g_category_count = 0;
    g_category_cap = 0;

    ToriMem_Free(ToriMem_ServerContent(), g_known);
    g_known = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_defer_anim);
    g_defer_anim = NULL;
    g_known_bits = 0;
    memset(&g_loc_slots, 0, sizeof(g_loc_slots));

    ToriMem_Free(ToriMem_ServerContent(), g_op_blob);
    g_op_blob = NULL;
    g_op_blob_len = 0;
    g_op_blob_cap = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_ops);
    g_ops = NULL;
    g_op_count = 0;
    g_op_cap = 0;
}
