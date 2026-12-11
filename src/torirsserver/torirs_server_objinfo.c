/*
 * Obj metadata for the mock server, straight out of the same cache the client
 * boots from.
 *
 * Only four fields matter here, and three of them are the equipment story:
 * `wearpos_1` is the slot an item goes in, and `wearpos_2` / `wearpos_3` are
 * the extra slots it claims — which is how the cache encodes both "this bow is
 * two-handed" (weapon + shield) and "this full helm covers your hair and jaw"
 * (head + hair + jaw). Deriving equipment from the cache instead of a
 * hand-written table means every wearable item in the game works, and the
 * appearance hiding rules come out right for free.
 *
 * The whole obj table decodes in about 0.1 s, so it is read once at startup
 * rather than lazily per id.
 */
#include "torirs_server_servpack.h"
#include "mem/torirs_mem.h"
#include "torirs_server.h"
#include <assert.h>

#include <rscache.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct ToriRSServerObjInfo* g_objs;
/* Rows in g_objs: one per SLOT (torirs_server_idslot.h). A client-range obj is
 * its own slot; a server-only one (0x01000000 + n) folds on after the highest
 * client-range record, so it costs one row, not 16M. */
static int g_obj_count;
static struct ToriRSServerIdSlots g_obj_slots;

/* The row `obj_id` occupies, or -1. */
static int
obj_slot(int obj_id)
{
    int slot;

    if( !g_objs )
        return -1;
    slot = ToriRSServer_IdSlot(&g_obj_slots, obj_id);
    return slot < g_obj_count ? slot : -1;
}

static const struct ToriRSServerObjInfo k_unknown = {
    .name = "item",
    .wearpos = -1,
    .wearpos_2 = -1,
    .wearpos_3 = -1,
    .stackable = 0,
    .cost = 1,
    .members = 0,
    .tradeable = 1,
    .noted_id = -1,
    .noted_template = -1,
    .cert_id = -1,
    .placeholder_id = -1,
    .placeholder_template = -1,
};

/*
 * Copy the combat bonuses out of the record's param table.
 *
 * Param ids 0..11 are the twelve equipment bonuses (see ToriRSServerCombatParam) and
 * 14 is the attack rate in ticks — an OldSchool convention, documented by
 * OpenRune's ParamMapper and confirmed against cache.osrs230 before anything
 * was built on it. Anything else in the table is left alone: `params` also
 * carries skill requirements, slayer categories and quest flags.
 *
 * `kinds[i] != 0` means a string param, whose `values[i]` is a `char*` — reading
 * it as an int is a wild pointer dereference, not a wrong number.
 */
static void
read_combat_params(
    const struct RSCache_Params* params,
    int* bonus,
    int* attackrate,
    int* has_params)
{
    for( int i = 0; i < params->count; i++ )
    {
        int key = params->keys[i];
        int value;

        if( params->kinds[i] != 0 || !params->values[i] )
            continue;
        value = *(const int*)params->values[i];

        if( key >= 0 && key < 12 )
        {
            bonus[key] = value;
            *has_params = 1;
        }
        else if( key == 14 )
        {
            *attackrate = value;
            *has_params = 1;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Equipment requirements                                              */
/* ------------------------------------------------------------------ */

static struct ToriRSServerObjRequire* g_requires;
static int g_require_count;
static int g_require_capacity;
static int g_require_from_cache;

/** Which skills can gate *wearing* something.
 *
 * The cache's 434/436 pair states a requirement to *use* a record, and for a
 * wearable obj "use" sometimes means "make": a fire battlestaff reads Crafting
 * 62, which is what it takes to build one rather than to hold it. Nineteen
 * records in cache.osrs239 are like that, so being wearable is not the test —
 * the skill is, because no combat skill is ever a creation requirement. A
 * non-combat requirement that really does gate wearing (a skill cape needs 99,
 * a larupia hat needs 28 Hunter) comes in through the `.obj` overlay instead,
 * where it is stated deliberately rather than inferred. */
static int
gates_wearing(int stat)
{
    switch( stat )
    {
    case TORIRSSERVER_STAT_ATTACK:
    case TORIRSSERVER_STAT_DEFENCE:
    case TORIRSSERVER_STAT_STRENGTH:
    case TORIRSSERVER_STAT_HITPOINTS:
    case TORIRSSERVER_STAT_RANGED:
    case TORIRSSERVER_STAT_PRAYER:
    case TORIRSSERVER_STAT_MAGIC:
        return 1;
    default:
        return 0;
    }
}

/** The table is kept sorted by obj id so a lookup is a binary search; ids arrive
 *  in ascending order from the decode pass, and the overlay's inserts are rare
 *  enough that shifting is cheaper than a second index. */
static int
require_index(int obj_id)
{
    int low = 0;
    int high = g_require_count - 1;

    while( low <= high )
    {
        int mid = low + ((high - low) / 2);

        if( g_requires[mid].obj_id < obj_id )
            low = mid + 1;
        else if( g_requires[mid].obj_id > obj_id )
            high = mid - 1;
        else
            return mid;
    }
    return -(low + 1); /* -(insertion point) - 1, like bsearch's cousins */
}

static struct ToriRSServerObjRequire*
require_slot(int obj_id)
{
    int index = require_index(obj_id);

    if( index >= 0 )
        return &g_requires[index];

    index = -(index + 1);
    if( g_require_count == g_require_capacity )
    {
        int capacity = g_require_capacity ? g_require_capacity * 2 : 256;
        struct ToriRSServerObjRequire* grown = (struct ToriRSServerObjRequire*)ToriMem_Realloc(
            ToriMem_ServerContent(), g_requires, (size_t)capacity * sizeof(*grown));
        g_requires = grown;
        g_require_capacity = capacity;
    }
    memmove(&g_requires[index + 1], &g_requires[index],
            (size_t)(g_require_count - index) * sizeof(*g_requires));
    memset(&g_requires[index], 0, sizeof(g_requires[index]));
    g_requires[index].obj_id = obj_id;
    g_require_count++;
    return &g_requires[index];
}

const struct ToriRSServerObjRequire*
ToriRSServer_ObjRequire(int obj_id)
{
    int index;

    if( obj_id < 0 || !g_requires )
        return NULL;
    index = require_index(obj_id);
    return index >= 0 ? &g_requires[index] : NULL;
}

int
ToriRSServer_ObjRequireSet(
    int obj_id,
    const int* stats,
    const int* levels,
    int count)
{
    struct ToriRSServerObjRequire* entry;

    if( obj_id < 0 || count < 0 || count > TORIRSSERVER_OBJ_REQUIRE_MAX )
        return 0;
    /* An empty statement (`levelrequire=empty`, which every obj that requires
     * nothing now states) is "no requirement": no entry, so `ToriRSServer_ObjRequire`
     * keeps answering NULL for it, and one the cache seeded is withdrawn. */
    if( count == 0 )
    {
        int index = g_requires ? require_index(obj_id) : -1;

        if( index >= 0 )
        {
            memmove(&g_requires[index], &g_requires[index + 1],
                    (size_t)(g_require_count - index - 1) * sizeof(*g_requires));
            g_require_count--;
        }
        return 1;
    }
    entry = require_slot(obj_id);
    if( !entry )
        return 0;
    entry->count = 0;
    for( int i = 0; i < count; i++ )
    {
        entry->req[entry->count].stat = stats[i];
        entry->req[entry->count].level = levels[i];
        entry->count++;
    }
    return 1;
}

void
ToriRSServer_ObjRequireCounts(
    int* total,
    int* from_cache)
{
    if( total )
        *total = g_require_count;
    if( from_cache )
        *from_cache = g_require_from_cache;
}

/*
 * Read the cache's own requirement pairs off one record.
 *
 * 434/436 and 435/437 are (skill, level), and that is all the room a cache
 * record has — which is why Void knight gear, with seven, cannot be stated in
 * one at all. A pair with only half of it present is ignored rather than
 * half-applied.
 */
static void
read_requirements(
    int obj_id,
    const struct RSCache_Params* params,
    int wearable)
{
    int skill[2] = { -1, -1 };
    int level[2] = { -1, -1 };
    int stats[2];
    int levels[2];
    int count = 0;

    /* A boolean, not a pointer: most objs are not wearable and have no
     * requirements to read. */
    if( !wearable )
        return;
    for( int i = 0; i < params->count; i++ )
    {
        int key = params->keys[i];
        int value;

        if( params->kinds[i] != 0 || !params->values[i] )
            continue;
        value = *(const int*)params->values[i];
        switch( key )
        {
        case 434: skill[0] = value; break;
        case 436: level[0] = value; break;
        case 435: skill[1] = value; break;
        case 437: level[1] = value; break;
        default: break;
        }
    }
    for( int i = 0; i < 2; i++ )
    {
        if( skill[i] < 0 || level[i] <= 0 || !gates_wearing(skill[i]) )
            continue;
        stats[count] = skill[i];
        levels[count] = level[i];
        count++;
    }
    if( count && ToriRSServer_ObjRequireSet(obj_id, stats, levels, count) )
        g_require_from_cache++;
}


/* ------------------------------------------------------------------ */
/* The obj param table                                                 */
/* ------------------------------------------------------------------ */

/*
 * Every param on every obj record, kept so `oc_param` can answer.
 *
 * `docs/osrs230_mockserver.md` §3.13d listed `oc_param` as blocked on data
 * rather than effort: the param's declared *type* decides whether the result
 * lands on the int stack or the string stack, "and no decoder here keeps a
 * general per-record param table to answer that from". This is that table. The
 * type half now exists too, in `configs/all.param` — see
 * `ToriRSServer_ContentParamType`.
 *
 * Flat and sorted rather than per-obj lists: 53,853 rows across 11,712 objs, so
 * one array of 12-byte rows is ~630 KB and a lookup is two binary searches'
 * worth of comparisons. Per-obj vectors would be 11,712 allocations for the same
 * data, and this tree has already been through one pass of shrinking the boot
 * heap (docs — memtrace).
 *
 * It is sorted explicitly after the load, not "by construction". The decode loop
 * does walk obj ids in order, but a *record's own* params arrive in whatever
 * order the cache wrote them and that is not ascending by key — which the first
 * version of this got wrong, and the symptom was `oc_param(magic_longbow,
 * rangeattack)` returning nothing at all rather than 69. A binary search over
 * an almost-sorted array is exactly the bug that looks like missing data.
 *
 * String values are strdup'd because the record they came from is freed
 * immediately after `record()` returns. 2,722 of the rows are strings.
 */
struct ObjParam
{
    int32_t obj_id;
    int32_t key;
    /** The int value, or 0 when this row is a string. */
    int32_t ival;
    /** Owned. NULL unless the cache marked this entry a string. */
    char* sval;
};

static struct ObjParam* g_obj_params;
static int g_obj_param_count;
static int g_obj_param_capacity;

static int
compare_obj_param(
    const void* a,
    const void* b)
{
    const struct ObjParam* left = (const struct ObjParam*)a;
    const struct ObjParam* right = (const struct ObjParam*)b;

    if( left->obj_id != right->obj_id )
        return left->obj_id < right->obj_id ? -1 : 1;
    if( left->key != right->key )
        return left->key < right->key ? -1 : 1;
    return 0;
}

static void
add_param(
    int obj_id,
    int key,
    int ival,
    const char* sval)
{
    struct ObjParam* row;

    if( g_obj_param_count == g_obj_param_capacity )
    {
        int capacity = g_obj_param_capacity ? g_obj_param_capacity * 2 : 4096;
        struct ObjParam* grown = (struct ObjParam*)ToriMem_Realloc(
            ToriMem_ServerContent(), g_obj_params, (size_t)capacity * sizeof(*grown));
        g_obj_params = grown;
        g_obj_param_capacity = capacity;
    }
    row = &g_obj_params[g_obj_param_count++];
    row->obj_id = obj_id;
    row->key = key;
    row->ival = ival;
    row->sval = sval ? ToriMem_Strdup(ToriMem_ServerContent(), sval) : NULL;
}

static void
read_params(
    int obj_id,
    const struct RSCache_Params* params)
{
    for( int i = 0; i < params->count; i++ )
    {
        if( !params->values[i] )
            continue;
        if( params->kinds[i] == RSCACHE_PARAM_STRING )
            add_param(obj_id, params->keys[i], 0, (const char*)params->values[i]);
        else if( params->kinds[i] == RSCACHE_PARAM_INT )
            add_param(obj_id, params->keys[i], *(const int*)params->values[i], NULL);
        /*
         * RSCACHE_PARAM_LONG is dropped rather than truncated. An 8-byte value
         * squeezed into the VM's 32-bit int stack is a wrong answer that looks
         * like a right one; a missing param reports as "not set", which is a
         * state content already has to handle. cache.osrs239 emits none.
         */
    }
}

const struct ToriRSServerObjParam*
ToriRSServer_ObjParam(
    int obj_id,
    int param_id)
{
    int low = 0;
    int high = g_obj_param_count - 1;

    while( low <= high )
    {
        int mid = (low + high) / 2;
        struct ObjParam* row = &g_obj_params[mid];

        if( row->obj_id < obj_id || (row->obj_id == obj_id && row->key < param_id) )
            low = mid + 1;
        else if( row->obj_id > obj_id || (row->obj_id == obj_id && row->key > param_id) )
            high = mid - 1;
        else
            return (const struct ToriRSServerObjParam*)row;
    }
    return NULL;
}

void
ToriRSServer_ObjInfoParamOverlay(
    int obj_id,
    int param_id,
    int value)
{
    int low = 0;
    int high = g_obj_param_count - 1;
    struct ObjParam* row;

    if( obj_id < 0 || param_id < 0 )
        return;

    /*
     * Keep the cache-loaded table sorted as overlays arrive. The old path
     * appended each missing row and qsort'd all ~54k cache params again. A
     * content tree with many authored obj params consequently spent most of
     * embedded-server startup sorting the same rows thousands of times.
     *
     * This is the same lower-bound search as ToriRSServer_ObjParam. If the row is
     * present, replace it. Otherwise `low` is its sorted insertion point, so a
     * single memmove preserves the lookup invariant immediately (including for
     * another overlay of the same key later in this load).
     */
    while( low <= high )
    {
        int mid = (low + high) / 2;

        row = &g_obj_params[mid];
        if( row->obj_id < obj_id || (row->obj_id == obj_id && row->key < param_id) )
        {
            low = mid + 1;
        }
        else if( row->obj_id > obj_id || (row->obj_id == obj_id && row->key > param_id) )
        {
            high = mid - 1;
        }
        else
        {
            row->ival = value;
            ToriMem_Free(ToriMem_ServerContent(), row->sval);
            row->sval = NULL;
            return;
        }
    }

    if( g_obj_param_count == g_obj_param_capacity )
    {
        int capacity = g_obj_param_capacity ? g_obj_param_capacity * 2 : 4096;
        struct ObjParam* grown = (struct ObjParam*)ToriMem_Realloc(
            ToriMem_ServerContent(), g_obj_params, (size_t)capacity * sizeof(*grown));
        g_obj_params = grown;
        g_obj_param_capacity = capacity;
    }
    memmove(&g_obj_params[low + 1],
            &g_obj_params[low],
            (size_t)(g_obj_param_count - low) * sizeof(*g_obj_params));
    row = &g_obj_params[low];
    row->obj_id = obj_id;
    row->key = param_id;
    row->ival = value;
    row->sval = NULL;
    g_obj_param_count++;
}

static void
record(
    int obj_id,
    const struct RSCache_Dat2ConfigObj* obj)
{
    struct ToriRSServerObjInfo* entry;
    int slot = obj_slot(obj_id);

    if( slot < 0 )
        return;
    entry = &g_objs[slot];
    entry->name = (obj->name && strcmp(obj->name, "null") != 0)
                      ? ToriMem_Strdup(ToriMem_ServerContent(), obj->name)
                      : NULL;
    /* Copied for the same reason the name is: the decoder's record is freed
     * behind this call. `oc_desc` is the only reader. */
    entry->desc = obj->examine ? ToriMem_Strdup(ToriMem_ServerContent(), obj->examine) : NULL;
    entry->wearpos = obj->wearpos_1;
    entry->wearpos_2 = obj->wearpos_2;
    entry->wearpos_3 = obj->wearpos_3;
    entry->known = 1;
    /* A note is stackable whatever its own `stacking_behaviour` says — every
     * one of them records 0, and the reference client tests
     * `stackable == 1 || notedTemplate != -1`. Without the second half a stack
     * of 20 noted swordfish occupies 20 backpack slots. */
    entry->stackable = obj->stacking_behaviour == 1 || obj->noted_template >= 0;
    entry->weight = obj->weight;
    entry->cost = obj->cost;
    entry->members = obj->is_members ? 1 : 0;
    entry->tradeable = obj->tradeable ? 1 : 0;
    /*
     * Notes, both directions, out of the same two fields.
     *
     * Opcode 97 (`noted_id`) is "the record on the other side of the note
     * link", and opcode 98 (`noted_template`) is what says which side this
     * record is on: a plain item leaves it -1 and points *forward* at its note,
     * a note sets it to the shared template (799) and points *back* at the
     * item. So both directions read straight out of the record and neither
     * needs an index — which is worth stating, because the pair does look like
     * one field and a flag until you print a few.
     *
     *   1511 Logs          noted 1512 / template   -1
     *   1512 "null"        noted 1511 / template  799
     */
    entry->noted_id = obj->noted_id;
    entry->noted_template = obj->noted_template;
    entry->cert_id = obj->noted_template < 0 ? obj->noted_id : -1;
    /* Placeholders, the same shape as notes above — opcodes 148/149. */
    entry->placeholder_id = obj->placeholder_id;
    entry->placeholder_template = obj->placeholder_template_id;
    for( int i = 0; i < 5; i++ )
        entry->if_ops[i] =
            obj->if_actions[i] ? ToriMem_Strdup(ToriMem_ServerContent(), obj->if_actions[i]) : NULL;

    /* Opcode 94, the general item category. Two things read it: the
     * `[opheld<n>,_<category>]` trigger, which is how content addresses "every
     * bone in the cache" without listing all 38, and the combat tab's varbit
     * sync — which must NOT write it raw: the weapon_category varbit carries a
     * different id space (the 0..35 weapon type keying DBTable 78), reached
     * via weapon_type_from_category(). Zero is the decoder's default *and* a
     * legal id, so callers that need to tell "unset" from "category 0" treat 0
     * as unset — the same thing the text config does by omitting the key. */
    entry->category = obj->category;

    entry->attackrate = 4;
    read_combat_params(&obj->params, entry->bonus, &entry->attackrate, &entry->has_params);
    read_requirements(obj_id, &obj->params, entry->wearpos >= 0);
    /* The whole param list, not only the fields above. Sorted by construction:
     * the decode loop walks obj ids in order and a record's own params arrive
     * in key order. */
    read_params(obj_id, &obj->params);
}

int
ToriRSServer_ObjInfoLoadRecords(const struct ToriRSServerKindRecords* records_in)
{
    struct RSCache profile = RSCache_ProfileZero();
    struct ToriRSServerKindRecords records;
    int loaded = 0;

    assert(records_in);
    records = *records_in;
    profile.game = RSCACHE_GAME_OLDSCHOOL;
    profile.epoch = RSCACHE_EPOCH_DAT2;
    profile.revision = TORIRSSERVER_CACHE_REVISION;

    /* file_ids are sparse, so size the table from the largest one rather than
     * from the file count -- through the id-to-slot mapping, so a server-only
     * record adds one row past the highest client-range one. */
    ToriRSServer_IdSlotsDense(records.ids, records.count, &g_obj_slots);
    if( ToriRSServer_IdSlotsUsed(&g_obj_slots) > g_obj_count )
        g_obj_count = ToriRSServer_IdSlotsUsed(&g_obj_slots);
    g_objs = ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)(g_obj_count > 0 ? g_obj_count : 1), sizeof(*g_objs));
    assert(g_objs);
    for( int i = 0; i < g_obj_count; i++ )
    {
        g_objs[i].wearpos = -1;
        g_objs[i].wearpos_2 = -1;
        g_objs[i].wearpos_3 = -1;
        g_objs[i].cost = 1;
        g_objs[i].members = 0;
        g_objs[i].tradeable = 1;
        g_objs[i].noted_id = -1;
        g_objs[i].noted_template = -1;
        g_objs[i].cert_id = -1;
        g_objs[i].placeholder_id = -1;
        g_objs[i].placeholder_template = -1;
    }

    for( int i = 0; i < records.count; i++ )
    {
        struct RSCache_Dat2ConfigObj* obj;
        int file_id = records.ids[i];
        if( (int)records.sizes[i] <= 0 )
            continue;
        obj = RSCache_Dat2ConfigObjNewDecodeProfile(
            &profile, (char*)records.files[i], (int)records.sizes[i]);
        if( !obj )
            continue;
        record(file_id, obj);
        RSCache_Dat2ConfigObjFree(obj);
        loaded++;
    }

    /* The param table is binary-searched, so it has to actually be ordered —
     * see the note on `struct ObjParam`. */
    qsort(g_obj_params, (size_t)g_obj_param_count, sizeof(*g_obj_params), compare_obj_param);

    /* A note takes its name from the item it stands for — its own record says
     * `null`. Borrowing it here rather than at every call site means a message
     * about a note reads as "Swordfish" instead of "item". */
    for( int id = 0; id < g_obj_count; id++ )
    {
        int real = obj_slot(g_objs[id].noted_id);

        if( g_objs[id].name || g_objs[id].noted_template < 0 )
            continue;
        if( real < 0 || !g_objs[real].name )
            continue;
        g_objs[id].name = ToriMem_Strdup(ToriMem_ServerContent(), g_objs[real].name);
        /* And its examine text, which a note record states no more than it
         * states a name — the whole of `[cert_rake]` is `certlink` plus
         * `certtemplate`. The real client composes "Swapping this note at any
         * bank…" from the template; borrowing the item's own line is the
         * closest a server-side `oc_desc` can get without inventing text. */
        if( !g_objs[id].desc && g_objs[real].desc )
            g_objs[id].desc = ToriMem_Strdup(ToriMem_ServerContent(), g_objs[real].desc);
    }

    /* A bank placeholder is `null` in the cache for the same reason a note is,
     * and borrows the same way. Without this every server-side sentence about
     * one — `::container`, a "Released N placeholder(s)" line, an examine —
     * reads "item", and the two forms of one object stop looking related. */
    for( int id = 0; id < g_obj_count; id++ )
    {
        int real = obj_slot(g_objs[id].placeholder_id);

        if( g_objs[id].name || g_objs[id].placeholder_template < 0 )
            continue;
        if( real < 0 || !g_objs[real].name )
            continue;
        g_objs[id].name = ToriMem_Strdup(ToriMem_ServerContent(), g_objs[real].name);
        if( !g_objs[id].desc && g_objs[real].desc )
            g_objs[id].desc = ToriMem_Strdup(ToriMem_ServerContent(), g_objs[real].desc);
    }

    return loaded;
}

int
ToriRSServer_ObjInfoLoad(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int loaded;

    /* The server pack's client records: the merge of the tree, encoded by the
     * codec this decoder reads. */
    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_OBJECT, &records) )
        return -1;
    loaded = ToriRSServer_ObjInfoLoadRecords(&records);
    ToriRSServer_ServPackKindFree(&records);
    fprintf(stderr,
            "torirsserver: obj metadata loaded (%d records from %s, %d params in %zu KB)\n",
            loaded, pack->dir, g_obj_param_count,
            ((size_t)g_obj_param_count * sizeof(struct ObjParam)) / 1024);
    return loaded;
}

const struct ToriRSServerIdSlots*
ToriRSServer_ObjInfoSlots(void)
{
    return &g_obj_slots;
}

void
ToriRSServer_ObjInfoFree(void)
{
    for( int i = 0; i < g_obj_count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), (void*)g_objs[i].name);
        ToriMem_Free(ToriMem_ServerContent(), (void*)g_objs[i].desc);
        for( int op = 0; op < 5; op++ )
            ToriMem_Free(ToriMem_ServerContent(), (void*)g_objs[i].if_ops[op]);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_objs);
    g_objs = NULL;
    g_obj_count = 0;
    memset(&g_obj_slots, 0, sizeof(g_obj_slots));

    ToriMem_Free(ToriMem_ServerContent(), g_requires);
    g_requires = NULL;
    g_require_count = 0;
    g_require_capacity = 0;
    g_require_from_cache = 0;

    for( int i = 0; i < g_obj_param_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), g_obj_params[i].sval);
    ToriMem_Free(ToriMem_ServerContent(), g_obj_params);
    g_obj_params = NULL;
    g_obj_param_count = 0;
    g_obj_param_capacity = 0;
}

int
ToriRSServer_ObjInfoCategoryOverlay(
    int obj_id,
    int category)
{
    assert(category > 0);

    /*
     * Rank 1 over rank 0, one field, in place — and in place is the difference
     * from `ToriRSServer_ObjInfoParamOverlay`, which keeps its own table because a
     * param has no home in `struct ToriRSServerObjInfo`. Category does have one, and
     * every reader already goes through it (`ToriRSServer_ObjInfo(id)->category`), so
     * a side table would be a second answer to a question with one field.
     *
     * Safe to write here only because the boot order puts `ToriRSServer_ObjInfoLoad`
     * before `ToriRSServer_ContentLoad` (torirs_server_boot.c). An obj id the cache never
     * decoded has no slot to overlay, and that is a content bug rather than a
     * silent one — the caller reports it.
     */
    int slot = obj_slot(obj_id);

    if( slot < 0 )
        return 0;
    g_objs[slot].category = category;
    /* An id the cache left unnamed is still overlayable, but it has to become
     * `known` or `ToriRSServer_ObjInfo` hands back the shared blank and the category
     * this line just set is unreachable. */
    g_objs[slot].known = 1;
    return 1;
}

int
ToriRSServer_ObjCategoryMembers(int category)
{
    int members = 0;

    if( !g_objs || category <= 0 )
        return 0;
    for( int i = 0; i < g_obj_count; i++ )
    {
        if( g_objs[i].category == category )
            members++;
    }
    return members;
}

const struct ToriRSServerObjInfo*
ToriRSServer_ObjInfo(int obj_id)
{
    /* Keyed on `known`, not on the name: a record with no name is still a
     * record, and every one of the game's ~8,000 notes is one. */
    int slot = obj_slot(obj_id);

    if( slot < 0 || !g_objs[slot].known )
        return &k_unknown;
    return &g_objs[slot];
}

int
ToriRSServer_ObjInfoCount(void)
{
    /* An exclusive bound on the client-range ids, which every caller loops
     * over; server-only objs sit past the base, reached by id. */
    return g_objs ? g_obj_slots.client_top : 0;
}
