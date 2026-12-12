/*
 * Varbits: named bit ranges inside player variables.
 *
 * The ranges come from the cache (config group 14) and nowhere else. That is
 * deliberate — the *client* reads the same records to unpack what the server
 * packs, so authoring them again in a config would be a second source of truth
 * with nothing keeping the two in step.
 *
 * What content owns is the *names*: its varbit names map
 * `weapon_category` to 357 and `combat_level` to 13027, imported from
 * OpenRune's gameval table like every other id.
 *
 * Same one-pass decode as ToriRSServer_ObjInfo: the group is 13,876 records at rev
 * 230 and decodes in a few milliseconds, so it is read once at startup rather
 * than lazily per id.
 */
#include "torirs_server_servpack.h"
#include "mem/torirs_mem.h"
#include "torirs_server.h"
#include <assert.h>

#include <rscache.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct VarbitRange
{
    int basevar;
    uint8_t startbit;
    uint8_t endbit;
};

/* Indexed by SLOT (torirs_server_idslot.h): a server-only varbit,
 * `0x01000000 + n`, folds onto the slots past the client range, so the table
 * is as long as the pack's varbits and not as long as the id. */
static struct VarbitRange* g_varbits;
static int g_varbit_count;
static struct ToriRSServerIdSlots g_varbit_slots;

/*
 * The varp namespace's mapping (ToriRSServer_VarpSlots). Identity below
 * TORIRSSERVER_VARP_COUNT -- the old rule -- until a server pack holding a
 * server-only varp is loaded.
 */
static struct ToriRSServerIdSlots g_varp_slots = {
    TORIRSSERVER_VARP_COUNT, 0, TORIRSSERVER_VARP_SLOTS, NULL, 0, NULL
};

/* The varp mapping's own storage (torirs_server_idslot.h): which direct ids
 * the server pack declares, and its client-range varps past the direct
 * ceiling, ascending. Built once per pack load by varp_map_build; a live
 * reload never rebuilds it (varp and varbit records are refused by
 * ToriRSServer_ControlReloadable: a restart reads them). */
static uint32_t* g_varp_declared;
static int32_t* g_varp_high;

/* The direct ceiling: below it a varp is its own slot. It is the varp
 * tables' client range, under 65,536. */
_Static_assert(TORIRSSERVER_VARP_COUNT <= 65536, "the direct varp range is 16 bits");

static int
int32_ascending(
    const void* a,
    const void* b)
{
    int32_t x = *(const int32_t*)a;
    int32_t y = *(const int32_t*)b;

    return (x > y) - (x < y);
}

/*
 * The varp mapping for the server pack's varp ids: direct below
 * TORIRSSERVER_VARP_COUNT (and never below `client_floor`, the client's own
 * varp array), with a bit per direct id the pack declares; client-range ids
 * past it in a sorted table; server-only ids folded on after. Returns 0, with
 * `out` holding what the ids would need, when they do not fit the varp tables.
 */
static int
varp_map_build(
    const int32_t* ids,
    int count,
    int32_t client_floor,
    struct ToriRSServerIdSlots* out)
{
    int32_t* direct = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)(count > 0 ? count : 1),
                                     sizeof(*direct));
    int direct_count = 0;
    int high_count = 0;
    int fits;

    assert(count == 0 || ids);
    assert(out);
    assert(direct);
    for( int i = 0; i < count; i++ )
    {
        if( ids[i] < 0 )
            continue;
        if( ids[i] >= TORIRSSERVER_VARP_COUNT && ids[i] < TORIRSSERVER_ID_SERVER_BASE )
            high_count++;
        else
            direct[direct_count++] = ids[i];
    }
    fits = ToriRSServer_IdSlotsFit(direct, direct_count, client_floor, TORIRSSERVER_VARP_COUNT,
                                   TORIRSSERVER_VARP_SLOTS, out);
    ToriMem_Free(ToriMem_ServerContent(), direct);
    if( !fits )
        return 0;
    if( (int64_t)ToriRSServer_IdSlotsUsed(out) + high_count > out->capacity )
    {
        out->high_count = high_count;
        return 0;
    }

    g_varp_declared = ToriMem_Calloc(ToriMem_ServerContent(),
                                     (size_t)(out->client_top + 31) / 32 + 1, sizeof(uint32_t));
    assert(g_varp_declared);
    for( int i = 0; i < count; i++ )
        if( ids[i] >= 0 && ids[i] < out->client_top )
            g_varp_declared[(uint32_t)ids[i] >> 5] |= 1u << (ids[i] & 31);
    out->declared = g_varp_declared;

    if( high_count > 0 )
    {
        int at = 0;

        g_varp_high = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)high_count, sizeof(int32_t));
        assert(g_varp_high);
        for( int i = 0; i < count; i++ )
            if( ids[i] >= TORIRSSERVER_VARP_COUNT && ids[i] < TORIRSSERVER_ID_SERVER_BASE )
                g_varp_high[at++] = ids[i];
        qsort(g_varp_high, (size_t)high_count, sizeof(int32_t), int32_ascending);
        out->high_ids = g_varp_high;
        out->high_count = high_count;
    }
    return 1;
}

const struct ToriRSServerIdSlots*
ToriRSServer_VarpSlots(void)
{
    return &g_varp_slots;
}

void
ToriRSServer_VarpSlotsSet(const struct ToriRSServerIdSlots* slots)
{
    assert(slots);
    assert(slots->client_top >= 0);
    assert(slots->server_count >= 0);
    assert(slots->capacity == TORIRSSERVER_VARP_SLOTS);
    assert(ToriRSServer_IdSlotsUsed(slots) <= slots->capacity);
    g_varp_slots = *slots;
}

/** The varbit's slot in g_varbits, or -1. */
static int
varbit_slot(int varbit_id)
{
    if( !g_varbits )
        return -1;
    return ToriRSServer_IdSlot(&g_varbit_slots, varbit_id);
}

int
ToriRSServer_VarbitSlot(int varbit)
{
    return varbit_slot(varbit);
}

/*
 * How many varbits are based on each varp — the *carrier* set, built once here
 * because it is the same table read backwards.
 *
 * Nothing needed it until the port did. `docs/LOSTCITY_PORT_TRIAGE.md` §7.5:
 * a 2004 varp is very often a rev-230 varbit range, so a whole-varp write is a
 * write to somebody else's state, and it compiles, runs, transmits and corrupts.
 * sscompile refuses that write at compile time off `configs/osrs243/all.varbit`; this is
 * the same fact at runtime, off the cache, for the writers a compiler cannot see.
 */
static uint16_t* g_carrier_bits;
static int g_carrier_count;

/** The highest varp any loaded varbit is based on; -1 until one is. */
static int g_max_basevar = -1;

/** Size of the varplayer config group the active client actually loads. */
static int g_client_varp_count;
/* The varps the CLIENT cache declares (the pack's client half), ascending:
 * what a modelled client (the scripted run's VarPManager) installs. */
static int32_t* g_client_varp_ids;
static int g_client_varp_id_count;

/** Non-zero while ToriRSServer_VarbitSet is patching a base varp — a varbit write
 *  reaching ToriRSServer_WorldSetVarp is the correct path, not a violation. */
static int g_patching;

int
ToriRSServer_VarbitLoad(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int highest = -1;
    int loaded = 0;

    assert(pack);
    ToriRSServer_VarbitFree();

    /*
     * The client's varp array is sized from the varps the CLIENT cache holds,
     * separately from the highest varbit carrier below: base cache.osrs239 has
     * varp records 0..5704 while a few varbits name carriers through 5724, and
     * transmitting carrier 5705 is an immediate ArrayIndexOutOfBoundsException in
     * the official client. The pack also holds the server's own allocated varps,
     * so the bound is the pack's client-routed id list, not its highest record.
     */
    if( !ToriRSServer_ServPackClientIds(pack, RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, &g_client_varp_ids,
                                        &g_client_varp_id_count) )
        return -1;
    g_client_varp_count =
        g_client_varp_id_count > 0 ? g_client_varp_ids[g_client_varp_id_count - 1] + 1 : 0;

    /*
     * The varp mapping, off the pack's own varp records: their highest
     * client-range id is where the server-only varps begin. A pack with no
     * server-only varp leaves the identity below TORIRSSERVER_VARP_COUNT,
     * which is the rule every table indexed by varp had before.
     */
    {
        struct ToriRSServerKindRecords varps;
        struct ToriRSServerIdSlots slots;

        if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, &varps) )
            return -1;
        if( !varp_map_build(varps.ids, varps.count, g_client_varp_count, &slots) )
        {
            fprintf(stderr,
                    "torirsserver: the server pack's varps need %d slots (%d direct, %d wide "
                    "client-range, %d server-only) and the engine holds %d -- raise "
                    "TORIRSSERVER_VARP_SERVER_ONLY_MAX or TORIRSSERVER_VARP_SERVER_HEADROOM "
                    "(torirs_server.h)\n",
                    ToriRSServer_IdSlotsUsed(&slots) + (slots.high_ids ? 0 : slots.high_count),
                    slots.client_top, slots.high_count, slots.server_count,
                    TORIRSSERVER_VARP_SLOTS);
            ToriRSServer_ServPackKindFree(&varps);
            return -1;
        }
        ToriRSServer_VarpSlotsSet(&slots);
        ToriRSServer_ServPackKindFree(&varps);
    }

    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_VARBIT, &records) )
        return -1;

    for( int i = 0; i < records.count; i++ )
    {
        if( records.ids[i] > highest )
            highest = records.ids[i];
    }
    if( highest < 0 )
    {
        ToriRSServer_ServPackKindFree(&records);
        return 0;
    }

    /* No ceiling of its own: the table is exactly as long as the pack needs. */
    ToriRSServer_IdSlotsDense(records.ids, records.count, &g_varbit_slots);
    g_varbit_count = ToriRSServer_IdSlotsUsed(&g_varbit_slots);
    g_varbits = ToriMem_Calloc(ToriMem_ServerContent(), (size_t)g_varbit_count, sizeof(*g_varbits));
    assert(g_varbits);
    /* -1 is "absent". A zeroed slot would read as varp 0, which is a real varp,
     * so every unknown varbit would silently alias it. */
    for( int i = 0; i < g_varbit_count; i++ )
        g_varbits[i].basevar = -1;

    struct RSCache pack_profile = ToriRSServer_PackProfile();

    for( int i = 0; i < records.count; i++ )
    {
        int id = ToriRSServer_IdSlot(&g_varbit_slots, records.ids[i]);
        struct RSCache_Dat2ConfigVarbit entry;

        if( id < 0 || id >= g_varbit_count || (int)records.sizes[i] <= 0 )
            continue;
        memset(&entry, 0, sizeof(entry));
        /* The pack's form: a wide set's varbits carry a four-byte basevar. */
        RSCache_Dat2ConfigVarbitDecodeProfile(&pack_profile, &entry, records.files[i],
                                              (int)records.sizes[i]);
        g_varbits[id].basevar = entry.basevar;
        g_varbits[id].startbit = (uint8_t)entry.startbit;
        g_varbits[id].endbit = (uint8_t)entry.endbit;
        loaded++;
        RSCache_Dat2ConfigVarbitFreeInplace(&entry);
    }

    /* The reverse index. Sized off the varp table rather than the highest
     * basevar seen: a carrier query for a varp past the end must answer 0, not
     * read off the array. */
    g_carrier_count = TORIRSSERVER_VARP_SLOTS;
    g_carrier_bits =
        ToriMem_Calloc(ToriMem_ServerContent(), (size_t)g_carrier_count, sizeof(*g_carrier_bits));
    /* The ceiling is measured over every basevar, including any past the end of
     * the reverse index — that case is exactly the one worth hearing about. */
    for( int i = 0; i < g_varbit_count; i++ )
        if( g_varbits[i].basevar > g_max_basevar )
            g_max_basevar = g_varbits[i].basevar;

    if( g_carrier_bits )
    {
        int carriers = 0;
        int max_base = g_max_basevar;

        for( int i = 0; i < g_varbit_count; i++ )
        {
            int base = ToriRSServer_VarpSlot(g_varbits[i].basevar);

            if( base < 0 || base >= g_carrier_count )
                continue;
            if( g_carrier_bits[base]++ == 0 )
                carriers++;
        }
        fprintf(stderr, "torirsserver: %d varp(s) carry varbits (highest basevar %d)\n", carriers,
                max_base);
        /*
         * The cache's varps and the tree's must not overlap, and this is the
         * only place that can tell.
         *
         * `tools/ss_allocate.py` hands out server varp ids from one past the
         * largest the *content tree* knows about, which it reads from
         * `configs/osrs243/all.varp` — an export, and only as current as whenever it
         * was taken. TORIRSSERVER_VARP_CACHE_MAX is the engine's copy of the same
         * number. If the cache actually running carries varbits above that
         * line, then every one of them shares a slot with a server varp, and
         * the two corrupt each other in both directions: `~player_combat_stat`
         * writing `%com_slashattack` looks like a whole-varp write over
         * somebody's packed bits, and the packed bits' owner overwrites the
         * combat stat right back.
         *
         * It is not a fatal, because the collision only bites the varps that
         * actually overlap and the world is still worth booting -- but it is
         * the root cause of any whole-varp complaint about a varp at or above
         * the line, so say it once, here, rather than leaving each write to be
         * misdiagnosed as content writing the wrong thing.
         */
        if( max_base >= TORIRSSERVER_VARP_CACHE_MAX && max_base < TORIRSSERVER_ID_SERVER_BASE )
            fprintf(stderr,
                    "torirsserver: this cache carries varbits up to varp %d, past the %d the "
                    "engine assumes — server varps %d..%d collide with cache varbits; "
                    "re-export configs/osrs243/all.varp, re-run tools/ss_allocate.py and raise "
                    "TORIRSSERVER_VARP_CACHE_MAX\n",
                    max_base, TORIRSSERVER_VARP_CACHE_MAX - 1, TORIRSSERVER_VARP_CACHE_MAX, max_base);
    }
    else
        g_carrier_count = 0;

    ToriRSServer_ServPackKindFree(&records);
    fprintf(stderr, "torirsserver: varbit table loaded (%d records from %s)\n", loaded, pack->dir);
    fprintf(stderr, "torirsserver: client varp capacity %d from %s\n",
            g_client_varp_count, pack->dir);
    return loaded;
}

void
ToriRSServer_VarpUndeclared(int varp)
{
    fprintf(stderr,
            "torirsserver: varp %d is not declared by the server pack (client range 0..%d, "
            "%d wide, %d server-only) and was used to index a varp table\n",
            varp, g_varp_slots.client_top - 1, g_varp_slots.high_count, g_varp_slots.server_count);
    abort();
}

int
ToriRSServer_VarpClientCount(void)
{
    return g_client_varp_count;
}

int
ToriRSServer_VarpClientIds(const int32_t** out_ids)
{
    assert(out_ids);
    *out_ids = g_client_varp_ids;
    return g_client_varp_id_count;
}

void
ToriRSServer_VarbitFree(void)
{
    ToriMem_Free(ToriMem_ServerContent(), g_varbits);
    g_varbits = NULL;
    g_varbit_count = 0;
    g_client_varp_count = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_client_varp_ids);
    g_client_varp_ids = NULL;
    g_client_varp_id_count = 0;
    g_varbit_slots = ToriRSServer_IdSlotsIdentity(0);
    g_varp_slots = ToriRSServer_IdSlotsIdentity(TORIRSSERVER_VARP_COUNT);
    g_varp_slots.capacity = TORIRSSERVER_VARP_SLOTS;
    ToriMem_Free(ToriMem_ServerContent(), g_varp_declared);
    g_varp_declared = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_varp_high);
    g_varp_high = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_carrier_bits);
    g_carrier_bits = NULL;
    g_carrier_count = 0;
    g_max_basevar = -1;
    g_patching = 0;
}

int
ToriRSServer_VarbitMaxBasevar(void)
{
    return g_max_basevar;
}

int
ToriRSServer_VarbitRange(
    int varbit_id,
    int* basevar,
    int* startbit,
    int* endbit)
{
    int slot = varbit_slot(varbit_id);

    assert(basevar);
    assert(startbit);
    assert(endbit);
    if( slot < 0 || slot >= g_varbit_count )
        return 0;
    if( g_varbits[slot].basevar < 0 )
        return 0;
    *basevar = g_varbits[slot].basevar;
    *startbit = g_varbits[slot].startbit;
    *endbit = g_varbits[slot].endbit;
    return 1;
}

int
ToriRSServer_VarbitCarrierBits(int varp)
{
    int slot = ToriRSServer_VarpSlot(varp);

    if( !g_carrier_bits || slot < 0 || slot >= g_carrier_count )
        return 0;
    return g_carrier_bits[slot];
}

int
ToriRSServer_VarbitPatching(void)
{
    return g_patching;
}

static const struct VarbitRange*
varbit_range(int varbit_id)
{
    int slot = varbit_slot(varbit_id);

    if( slot < 0 || slot >= g_varbit_count )
        return NULL;
    if( g_varbits[slot].basevar < 0 )
        return NULL;
    return &g_varbits[slot];
}

int
ToriRSServer_VarbitGet(
    const struct ToriRSServerPlayer* player,
    int varbit_id)
{
    const struct VarbitRange* range = varbit_range(varbit_id);
    int width;
    uint32_t mask;

    if( !range || ToriRSServer_VarpSlot(range->basevar) < 0 )
        return 0;
    width = range->endbit - range->startbit + 1;
    if( width <= 0 || width > 32 )
        return 0;
    mask = width >= 32 ? 0xffffffffu : ((1u << width) - 1u);
    return (int)(((uint32_t)ToriRSServer_Varp(player, range->basevar) >> range->startbit) & mask);
}

int
ToriRSServer_VarbitSet(
    struct ToriRSServer* srv,
    int varbit_id,
    int value)
{
    return ToriRSServer_VarbitSetOn(srv, srv->active_player, varbit_id, value);
}

/*
 * The same write, aimed at a NAMED player rather than at whoever's turn it is.
 *
 * `srv->active_player` is "whose turn is the server taking"; a script's active
 * player is whoever `huntnext` (or `p_finduid`) last selected, and inside an
 * `[ai_timer]` those are not the same thing — the npc phase has no player turn
 * at all. `SS_OP_PUSH_VARBIT` has always read from the SCRIPT's player and
 * `SS_OP_POP_VARBIT` wrote through the server's, so a script that walked a hunt
 * and wrote a varbit to each player read from one and wrote to another.
 *
 * That is a boss broadcasting anything to its room. The Theatre's health bar is
 * the case that found it: `~tob_hud_broadcast` hunts every player in the room
 * and sets three varbits on each, from the Maiden's own timer — and not one
 * VARP packet reached any client, because every write landed on whatever
 * `srv->active_player` happened to be (and on nobody at all when it was null).
 * The register said the bar had been pushed, the interface was mounted, the
 * client's `if_setonvartransmit` dispatch was in perfect order, and the wire
 * was empty.
 */
int
ToriRSServer_VarbitSetOn(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int varbit_id,
    int value)
{
    const struct VarbitRange* range = varbit_range(varbit_id);
    int width;
    uint32_t mask;
    uint32_t current;

    assert(srv);
    assert(player);
    if( !range || ToriRSServer_VarpSlot(range->basevar) < 0 )
        return -1;
    width = range->endbit - range->startbit + 1;
    if( width <= 0 || width > 32 )
        return -1;
    mask = width >= 32 ? 0xffffffffu : ((1u << width) - 1u);

    current = (uint32_t)ToriRSServer_Varp(player, range->basevar);
    current &= ~(mask << range->startbit);
    current |= ((uint32_t)value & mask) << range->startbit;
    /* Through the ordinary varp write, so the transmit gate and the
     * small/large encoder choice apply exactly as they would to a plain varp —
     * a varbit is a *view* of a varp, not a second kind of variable.
     *
     * The flag is what tells the carrier backstop that this write is the
     * *correct* way to touch a shared container. Without it the one path that
     * must write a carrier would be the only thing the check ever saw. */
    g_patching++;
    ToriRSServer_WorldSetVarpOn(srv, player, range->basevar, (int)current);
    g_patching--;
    return range->basevar;
}

/*
 * Several varbits of one carrier in one write, and so in one VARP packet: the
 * bits under `mask` set from `bits`, the rest of the word kept. The engine's
 * own fields that share a word with content's varbits (the date fields of
 * varp 3077 beside `busy`) go through here rather than a whole-varp write.
 */
void
ToriRSServer_VarbitSetBitsOn(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player,
    int varp,
    uint32_t mask,
    uint32_t bits)
{
    uint32_t current;

    assert(player);
    assert(varp >= 0);
    assert(ToriRSServer_VarpSlot(varp) >= 0);
    current = ((uint32_t)ToriRSServer_Varp(player, varp) & ~mask) | (bits & mask);
    g_patching++;
    ToriRSServer_WorldSetVarpOn(srv, player, varp, (int)current);
    g_patching--;
}
