/*
 * NPC metadata: names, and the menu ops the server may act on.
 *
 * Read from the server pack's npc client-record archives (`ToriRSServer_NpcInfoLoad`),
 * decoded with the same rscache npc decoder a client cache read uses — so every
 * field means what it meant — but from the merge of the content tree rather than
 * from whichever client cache is on disk. It is the only place that knows the
 * npc record's layout.
 *
 * Consumers include npc_name and the default greeting path. `npc_say` itself
 * no longer needs the name for a chatbox line — it sets NPC_INFO SAY only.
 */

#include "torirs_server.h"
#include "mem/torirs_mem.h"
#include "torirs_server_servpack.h"
#include <assert.h>

#include <rscache.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct ToriRSServerNpcInfo* g_npcs;
/* Rows in g_npcs: one per SLOT (torirs_server_idslot.h). A client-range npc is
 * its own row; a server-only one (0x01000000 + n) folds on after the highest
 * client-range record. */
static int g_npc_count;
static struct ToriRSServerIdSlots g_npc_slots;

/* The row `npc_id` occupies, or -1. */
static int
npc_slot(int npc_id)
{
    int slot;

    if( !g_npcs )
        return -1;
    slot = ToriRSServer_IdSlot(&g_npc_slots, npc_id);
    return slot < g_npc_count ? slot : -1;
}

static const struct ToriRSServerNpcInfo k_unknown = { .name = NULL, .combat_level = -1, .size = 0 };

/*
 * Combat bonuses out of the npc record's param table — the same ids as the obj
 * table (0..11 bonuses, 14 attack rate); see torirs_server_objinfo.c for why those
 * numbers are trustworthy. cache.osrs230's Guard (3254) reads stabdefence +18,
 * slashdefence +25, crushdefence +19, strengthbonus +5 and attackrate 4, which
 * is the whole reason a guard is a real fight and a man is not.
 */
static void
read_combat_params(
    const struct RSCache_Params* params,
    struct ToriRSServerNpcInfo* out)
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
            out->bonus[key] = value;
            out->has_params = 1;
        }
        else if( key == 14 )
        {
            out->attackrate = value;
            out->has_params = 1;
        }
    }
}

/* ------------------------------------------------------------------ */
/* The npc param table                                                 */
/* ------------------------------------------------------------------ */

/*
 * Every param on every npc record, kept so `nc_param` can answer.
 *
 * `read_combat_params` above already walks this exact list and throws all but
 * fourteen keys away. That is the whole gap `docs/osrs230_mockserver.md` §3.13d
 * called "blocked on data": the data was being decoded and discarded one line
 * from here, and the type half it also wanted has been in `configs/all.param`
 * since cachepack first unpacked it.
 *
 * Flat and sorted, for the reasons `torirs_server_objinfo.c` records at length: one
 * array of 16-byte rows beats a vector per record when most records have
 * between five and ten params, and the lookup is a binary search.
 *
 * Sorted explicitly, *not* by construction. The decode loop walks npc ids in
 * ascending order but a record's own params arrive in whatever order the cache
 * wrote them, which is not ascending by key — the obj table shipped with that
 * bug and it presents as missing data rather than as wrong data, because a
 * binary search over an almost-sorted array simply fails to find things.
 *
 * String values are strdup'd: the record they came from is freed as soon as the
 * decode loop moves on.
 */
struct NpcParam
{
    int32_t npc_id;
    int32_t key;
    int32_t ival;
    char* sval;
};

static struct NpcParam* g_npc_params;
static int g_npc_param_count;
static int g_npc_param_capacity;

static int
compare_npc_param(
    const void* a,
    const void* b)
{
    const struct NpcParam* left = (const struct NpcParam*)a;
    const struct NpcParam* right = (const struct NpcParam*)b;

    if( left->npc_id != right->npc_id )
        return left->npc_id < right->npc_id ? -1 : 1;
    if( left->key != right->key )
        return left->key < right->key ? -1 : 1;
    return 0;
}

static void
add_param(
    int npc_id,
    int key,
    int ival,
    const char* sval)
{
    struct NpcParam* row;

    if( g_npc_param_count == g_npc_param_capacity )
    {
        int capacity = g_npc_param_capacity ? g_npc_param_capacity * 2 : 4096;
        struct NpcParam* grown = (struct NpcParam*)ToriMem_Realloc(
            ToriMem_ServerContent(), g_npc_params, (size_t)capacity * sizeof(*grown));

        assert(grown);
        g_npc_params = grown;
        g_npc_param_capacity = capacity;
    }
    row = &g_npc_params[g_npc_param_count++];
    row->npc_id = npc_id;
    row->key = key;
    row->ival = ival;
    row->sval = sval ? ToriMem_Strdup(ToriMem_ServerContent(), sval) : NULL;
    assert(!sval || row->sval);
}

static void
read_params(
    int npc_id,
    const struct RSCache_Params* params)
{
    for( int i = 0; i < params->count; i++ )
    {
        if( !params->values[i] )
            continue;
        if( params->kinds[i] == RSCACHE_PARAM_STRING )
            add_param(npc_id, params->keys[i], 0, (const char*)params->values[i]);
        else if( params->kinds[i] == RSCACHE_PARAM_INT )
            add_param(npc_id, params->keys[i], *(const int*)params->values[i], NULL);
        /*
         * RSCACHE_PARAM_LONG is dropped rather than truncated, same call as the
         * obj table: eight bytes squeezed onto a 32-bit stack is a wrong answer
         * that looks right, where a missing param reports as "not set" — a state
         * content already handles. cache.osrs239's npc table emits none.
         */
    }
}

const struct ToriRSServerNpcParam*
ToriRSServer_NpcParam(
    int npc_id,
    int param_id)
{
    int low = 0;
    int high = g_npc_param_count - 1;

    while( low <= high )
    {
        int mid = (low + high) / 2;
        struct NpcParam* row = &g_npc_params[mid];

        if( row->npc_id < npc_id || (row->npc_id == npc_id && row->key < param_id) )
            low = mid + 1;
        else if( row->npc_id > npc_id || (row->npc_id == npc_id && row->key > param_id) )
            high = mid - 1;
        else
            return (const struct ToriRSServerNpcParam*)row;
    }
    return NULL;
}

/** The empty row an id holds until (unless) its record decodes. */
static void
npc_row_defaults(struct ToriRSServerNpcInfo* row)
{
    memset(row, 0, sizeof(*row));
    row->name = NULL;
    row->combat_level = -1;
    row->size = 1;
    row->turnspeed = 32; /* NpcType default; 0 is "never turns" */
    row->attackrate = 4;
    row->transform_varbit = -1;
    row->transform_varp = -1;
    for( int i = 0; i < TORIRSSERVER_NPC_HEADICON_SLOTS; i++ )
    {
        row->head_icon_group[i] = -1;
        row->head_icon_index[i] = -1;
    }
}

struct NpcLoad
{
    struct RSCache profile;
    int records;
    int failed;
    int capacity;
};

static void
npc_load_record(
    void* context,
    int id,
    const uint8_t* body,
    uint32_t size)
{
    struct NpcLoad* load = (struct NpcLoad*)context;
    struct RSCache_Dat2ConfigNpc* npc;
    int const npc_id = id;

    assert(load);
    assert(id >= 0);
    /* Ids arrive ascending, so the table grows to each new highest id; the gap
     * rows between sparse ids keep the defaults an absent record answers. The
     * row is the id's SLOT: a server-only id takes the next row past the
     * client range, not row 0x01000000. From here `id` is that row. */
    id = ToriRSServer_IdSlotsAppend(&g_npc_slots, npc_id);
    if( id >= load->capacity )
    {
        int want = load->capacity ? load->capacity : 4096;
        struct ToriRSServerNpcInfo* grown;

        while( want <= id )
            want *= 2;
        grown = (struct ToriRSServerNpcInfo*)ToriMem_Realloc(
            ToriMem_ServerContent(), g_npcs, (size_t)want * sizeof(*grown));
        assert(grown);
        for( int i = load->capacity; i < want; i++ )
            npc_row_defaults(&grown[i]);
        g_npcs = grown;
        load->capacity = want;
    }
    if( id >= g_npc_count )
        g_npc_count = id + 1;

    npc = RSCache_Dat2ConfigNpcNewDecodeProfile(&load->profile, (char*)body, (int)size);
    if( !npc )
    {
        /* A record the decoder refuses is one the client codec wrote and this
         * build cannot read: counted and reported as a stale pack. */
        load->failed++;
        return;
    }
    load->records++;

    if( npc->name && strcmp(npc->name, "null") != 0 )
    {
        g_npcs[id].name = ToriMem_Strdup(ToriMem_ServerContent(), npc->name);
        assert(g_npcs[id].name);
    }
    if( npc->desc && npc->desc[0] )
    {
        g_npcs[id].desc = ToriMem_Strdup(ToriMem_ServerContent(), npc->desc);
        assert(g_npcs[id].desc);
    }
    g_npcs[id].combat_level = npc->combat_level;
    g_npcs[id].size = npc->size > 0 ? npc->size : 1;
    g_npcs[id].turnspeed = npc->rotation_speed;
    g_npcs[id].recolour_count = npc->recolor_count;
    g_npcs[id].retexture_count = npc->retexture_count;
    /* Config opcode 18. Stored unconditionally, above the `name` gate the
     * accessor applies: a nameless multinpc instance still dispatches, and 1,585
     * of the categorised records in this cache have no name. 0 is the decoder's
     * "no category stated" and is deliberately not a name in
     * pack/category.pack — binding a trigger to 0 would match everything. */
    g_npcs[id].category = npc->category;
    /* Config opcode 106. Copied rather than borrowed: `RSCache_Dat2ConfigNpcFree`
     * below owns `npc->configs`. Stored above the name gate with `category`, for
     * the same reason — every record that carries a transform table is nameless. */
    /* Config opcode 102: every head icon slot, read as the client reads them
     * (torirs_npctype_from_rscache.c): a pre-210 record's bare index is in
     * no group. */
    assert(npc->head_icon_count <= TORIRSSERVER_NPC_HEADICON_SLOTS);
    for( int i = 0; i < npc->head_icon_count; i++ )
    {
        assert(npc->head_icon_sprite_index);
        g_npcs[id].head_icon_index[i] = npc->head_icon_sprite_index[i];
        if( npc->head_icon_archive_ids )
            g_npcs[id].head_icon_group[i] = npc->head_icon_archive_ids[i];
    }
    g_npcs[id].transform_varbit = npc->varbit_id;
    g_npcs[id].transform_varp = npc->varp_index;
    if( npc->configs && npc->configs_count > 0 )
    {
        g_npcs[id].transforms =
            (int*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)npc->configs_count * sizeof(int));
        assert(g_npcs[id].transforms);
        memcpy(g_npcs[id].transforms, npc->configs, (size_t)npc->configs_count * sizeof(int));
        g_npcs[id].transform_count = npc->configs_count;
    }
    /* An op the stream spells "hidden" (any case) decodes to NULL in `actions`,
     * as the client has it, with the spelling in `hidden_actions`. The server
     * keeps the spelling, as add_ops does for locs: a hidden op is the one a
     * skilling loop resumes on (every fishing spot's op4/op5, `p_opnpc(4)`),
     * and an absent op is one the engine refuses. */
    for( int op = 0; op < 5; op++ )
    {
        const char* text = npc->actions[op] ? npc->actions[op] : npc->hidden_actions[op];

        g_npcs[id].ops[op] = text ? ToriMem_Strdup(ToriMem_ServerContent(), text) : NULL;
        assert(!text || g_npcs[id].ops[op]);
    }
    read_combat_params(&npc->params, &g_npcs[id]);
    /* The whole list, not only the fourteen keys above. */
    read_params(npc_id, &npc->params);
    RSCache_Dat2ConfigNpcFree(npc);
}

/*
 * Every npc record, from the server pack's client-record archives.
 *
 * These are the bytes the client codec decodes — the same decoder a cache read
 * used, so every field means what it meant — but written by cachepack from the
 * merge of the whole tree (configs/ rank 0 and server/scripts overlays), not out
 * of whichever client cache happened to be on disk. The pack is the one source:
 * a record the tree changed reaches the server the moment the pack is rebuilt,
 * and a server-only record (`pack/npc.alloc`) has a body here though no client
 * cache holds it.
 */
int
ToriRSServer_NpcInfoLoad(struct RSCache_ServerPack* pack)
{
    struct NpcLoad load;
    int visited;

    assert(pack);
    ToriRSServer_NpcInfoFree();

    memset(&load, 0, sizeof(load));
    load.profile = RSCache_ProfileZero();
    load.profile.game = RSCACHE_GAME_OLDSCHOOL;
    load.profile.epoch = RSCACHE_EPOCH_DAT2;
    /* The declared revision decides every codec branch (rscache_profile.c), the
     * one cachepack encoded these records under (`meta.ini`). */
    load.profile.revision = TORIRSSERVER_CACHE_REVISION;

    visited = ToriRSServer_ServPackEachRecord(pack, RSCACHE_DAT2_CONFIG_KIND_NPC, npc_load_record,
                                              &load);
    if( visited < 0 || load.failed > 0 )
    {
        if( load.failed > 0 )
            fprintf(stderr,
                    "torirsserver: %d npc record(s) in the server pack do not decode — rebuild "
                    "it with `%s`\n",
                    load.failed, TORIRSSERVER_SERVPACK_FIX);
        ToriRSServer_NpcInfoFree();
        return 0;
    }
    if( visited == 0 )
    {
        fprintf(stderr,
                "torirsserver: the server pack holds no npc records — rebuild it with `%s`\n",
                TORIRSSERVER_SERVPACK_FIX);
        return 0;
    }

    /* Binary-searched, so it has to actually be ordered — see `struct
     * NpcParam`. */
    qsort(g_npc_params, (size_t)g_npc_param_count, sizeof(*g_npc_params), compare_npc_param);

    fprintf(stderr,
            "torirsserver: npc metadata loaded (%d records from %s, %d params in %zu KB)\n",
            load.records, pack->dir, g_npc_param_count,
            ((size_t)g_npc_param_count * sizeof(struct NpcParam)) / 1024);
    return 1;
}

int
ToriRSServer_NpcInfoLoadRecords(const struct ToriRSServerKindRecords* records)
{
    struct NpcLoad load;

    assert(records);
    ToriRSServer_NpcInfoFree();
    memset(&load, 0, sizeof(load));
    load.profile = RSCache_ProfileZero();
    load.profile.game = RSCACHE_GAME_OLDSCHOOL;
    load.profile.epoch = RSCACHE_EPOCH_DAT2;
    load.profile.revision = TORIRSSERVER_CACHE_REVISION;
    for( int i = 0; i < records->count; i++ )
        npc_load_record(&load, records->ids[i], records->files[i], records->sizes[i]);
    qsort(g_npc_params, (size_t)g_npc_param_count, sizeof(*g_npc_params), compare_npc_param);
    return load.failed ? -1 : load.records;
}

const struct ToriRSServerIdSlots*
ToriRSServer_NpcInfoSlots(void)
{
    return &g_npc_slots;
}

int
ToriRSServer_NpcInfoRows(void)
{
    return g_npc_count;
}

void
ToriRSServer_NpcInfoFree(void)
{
    if( g_npcs )
    {
        for( int i = 0; i < g_npc_count; i++ )
        {
            ToriMem_Free(ToriMem_ServerContent(), (void*)g_npcs[i].name);
            ToriMem_Free(ToriMem_ServerContent(), (void*)g_npcs[i].desc);
            ToriMem_Free(ToriMem_ServerContent(), g_npcs[i].transforms);
            for( int op = 0; op < 5; op++ )
                ToriMem_Free(ToriMem_ServerContent(), (void*)g_npcs[i].ops[op]);
        }
        ToriMem_Free(ToriMem_ServerContent(), g_npcs);
    }
    g_npcs = NULL;
    g_npc_count = 0;
    memset(&g_npc_slots, 0, sizeof(g_npc_slots));

    for( int i = 0; i < g_npc_param_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), g_npc_params[i].sval);
    ToriMem_Free(ToriMem_ServerContent(), g_npc_params);
    g_npc_params = NULL;
    g_npc_param_count = 0;
    g_npc_param_capacity = 0;
}

int
ToriRSServer_NpcInfoKnown(int npc_id)
{
    /* The same gate the accessor below applies, stated once each. */
    int slot = npc_slot(npc_id);

    return slot >= 0 && g_npcs[slot].name != NULL;
}

int
ToriRSServer_NpcInfoCount(void)
{
    /* An exclusive bound on the client-range ids, which callers loop over;
     * server-only npcs sit past the base, reached by id. */
    return g_npcs ? g_npc_slots.client_top : 0;
}

/**
 * The live child of a multinpc shell for this player's varps.
 *
 * The npc twin of `ToriRSServer_LocResolveTransform`, and deliberately written
 * to the CLIENT's rule rather than to the loc one: `App_NpctypeResolveMultiId`
 * walks the chain up to `TORIRS_NPC_MULTI_MAX_DEPTH` rungs and takes
 * `VarPManager_ResolveTransform`'s answer verbatim, INCLUDING a -1 in a
 * positional slot — a -1 there means "this npc is hidden at that value", not
 * "use the fallback", and the client already shipped that distinction
 * (`varp_manager.c`: "Falling through to the fallback here made internal
 * `multinpcN=-1` slots show the fallback form instead"). The two ends have to
 * agree about which record the player was offered, so this end copies the end
 * that built the menu.
 *
 * Reads the decoded row directly, not `ToriRSServer_NpcInfo`: that accessor
 * gates on a name and every shell record in this cache is nameless, so going
 * through it would answer "no transform table" for all 2,458 of them.
 *
 * The switch is a PLAYER's varp, so there is no such thing as resolving one
 * without a player: a caller that has none is asking the wrong question and
 * stops here rather than being handed the base id and carrying on with an
 * answer that only looks right on an account whose carrier is still zero.
 */
int
ToriRSServer_NpcResolveTransform(
    const struct ToriRSServerPlayer* player,
    int base_npc_id)
{
    int npc_id = base_npc_id;

    assert(player);

    /* Four rungs, the client's own `TORIRS_NPC_MULTI_MAX_DEPTH`
     * (`src/engine/torirs_types.h`), restated rather than included: a chained
     * shell resolves identically on both ends or the menu and the dispatch
     * disagree, and the engine header is not this layer's to pull in. */
    for( int guard = 0; guard < 4 && npc_id >= 0; guard++ )
    {
        const struct ToriRSServerNpcInfo* row;
        int index = -1;
        int resolved;

        if( npc_slot(npc_id) < 0 )
            return npc_id;
        row = &g_npcs[npc_slot(npc_id)];
        if( row->transform_count <= 0 || !row->transforms )
            return npc_id;

        if( row->transform_varbit != -1 )
            index = ToriRSServer_VarbitGet(player, row->transform_varbit);
        else if( ToriRSServer_VarpSlot(row->transform_varp) >= 0 )
            index = (int)ToriRSServer_Varp(player, row->transform_varp);

        if( index >= 0 && index < row->transform_count - 1 )
            resolved = row->transforms[index];
        else
            resolved = row->transforms[row->transform_count - 1];

        if( resolved < 0 )
            return -1;
        if( resolved == npc_id )
            return npc_id;
        npc_id = resolved;
    }
    return npc_id;
}

int
ToriRSServer_NpcCategory(int npc_id)
{
    int slot = npc_slot(npc_id);

    if( slot < 0 )
        return -1;
    /* Not `ToriRSServer_NpcInfo(npc_id)->category`: that accessor hides the whole row
     * of a nameless record, and the nameless records are exactly the multinpc
     * instances a trigger has to reach. See the header. */
    return g_npcs[slot].category > 0 ? g_npcs[slot].category : -1;
}

int
ToriRSServer_NpcCategoryMembers(int category)
{
    int members = 0;

    if( !g_npcs || category <= 0 )
        return 0;
    for( int i = 0; i < g_npc_count; i++ )
    {
        if( g_npcs[i].category == category )
            members++;
    }
    return members;
}

const struct ToriRSServerNpcInfo*
ToriRSServer_NpcInfo(int npc_id)
{
    static struct ToriRSServerNpcInfo placeholder;

    int slot = npc_slot(npc_id);

    if( slot >= 0 && g_npcs[slot].name )
        return &g_npcs[slot];

    /* Never NULL: a name is used in player-facing text, so an unknown id has to
     * render as something rather than crash the message that would have told
     * you which id it was. */
    placeholder = k_unknown;
    placeholder.name = "Someone";
    return &placeholder;
}

/*
 * The same row, ungated.
 *
 * `ToriRSServer_NpcInfo` above answers "what do I call this thing", and its
 * placeholder is right for that. Reading a *field* off it is a different
 * question and the name gate gives the wrong answer to it: 1,585 of
 * cache.osrs239's category-carrying npc records have no name, so
 * `npc_category` through the gated accessor would report 0 — "no category" —
 * for every multinpc instance in the game.
 */
const struct ToriRSServerNpcInfo*
ToriRSServer_NpcInfoRecord(int npc_id)
{
    int slot = npc_slot(npc_id);

    if( slot < 0 )
        return NULL;
    return &g_npcs[slot];
}
