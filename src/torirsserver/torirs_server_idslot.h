#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_IDSLOT_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_IDSLOT_H
/*
 * Content ids are 32-bit on the server (docs/PACK_REVCONFIG.md, "32-bit ids on
 * the server"), and a table indexed by one stays dense through ONE mapping:
 *
 *     slot = id < TORIRSSERVER_ID_SERVER_BASE
 *          ? id
 *          : client_top + (id - TORIRSSERVER_ID_SERVER_BASE)
 *
 * Ids below the base are the ones a client can see: Jagex's records and the
 * tree's client-listed ones. They keep their own number as their slot, so every
 * table indexed by one of them reads exactly as it did when it was indexed by
 * the id. Ids at and above the base are server-only records (`0x01000000 + n`,
 * the first id no 24-bit client field can hold); they fold down onto the slots
 * just past the client range.
 *
 * `client_top` comes from what the pack holds (one past its highest
 * client-range id). Until a namespace holds a server-only id, `client_top` is
 * the storage's own client ceiling and every id below it maps to itself -- the
 * rule the table had before this mapping existed. A server-only id makes the
 * ceiling the pack's: a client-range id at or past `client_top` would then share
 * a slot with a server-only one, so it no longer maps.
 *
 * This header is the mapping and nothing else: no state, no allocation. Each
 * namespace keeps its own `struct ToriRSServerIdSlots` beside its table.
 */
#include <assert.h>
#include <stdint.h>

/** The first server-only id. No 24-bit client field can hold it. */
#define TORIRSSERVER_ID_SERVER_BASE 0x01000000

/** 1 when `id` names a server-only record: one no client may ever be sent. */
#define TORIRSSERVER_ID_IS_SERVER_ONLY(id) ((int64_t)(id) >= (int64_t)TORIRSSERVER_ID_SERVER_BASE)

struct ToriRSServerIdSlots
{
    /** Slots [0, client_top) are ids [0, client_top). */
    int32_t client_top;
    /** Slots [client_top, client_top + server_count) are ids
     *  TORIRSSERVER_ID_SERVER_BASE + [0, server_count). */
    int32_t server_count;
    /** What the storage behind the mapping can hold; every slot is below it. */
    int32_t capacity;
};

/** The mapping for a namespace that holds no server-only id: every id below
 *  `capacity` is its own slot. */
static inline struct ToriRSServerIdSlots
ToriRSServer_IdSlotsIdentity(int32_t capacity)
{
    struct ToriRSServerIdSlots slots;

    assert(capacity >= 0);
    slots.client_top = capacity;
    slots.server_count = 0;
    slots.capacity = capacity;
    return slots;
}

/** Slots in use: the size a dense table behind this mapping needs. */
static inline int32_t
ToriRSServer_IdSlotsUsed(const struct ToriRSServerIdSlots* slots)
{
    assert(slots);
    return slots->client_top + slots->server_count;
}

/** The slot `id` occupies, or -1 when the mapping holds no such id. */
static inline int32_t
ToriRSServer_IdSlot(
    const struct ToriRSServerIdSlots* slots,
    int32_t id)
{
    assert(slots);
    if( id < 0 )
        return -1;
    if( id < TORIRSSERVER_ID_SERVER_BASE )
        return id < slots->client_top ? id : -1;
    if( id - TORIRSSERVER_ID_SERVER_BASE >= slots->server_count )
        return -1;
    return slots->client_top + (id - TORIRSSERVER_ID_SERVER_BASE);
}

/** The id held at `slot`, or -1 when the slot is past the mapping. The
 *  inverse of ToriRSServer_IdSlot, for a loop over a dense table. */
static inline int32_t
ToriRSServer_IdAtSlot(
    const struct ToriRSServerIdSlots* slots,
    int32_t slot)
{
    assert(slots);
    if( slot < 0 )
        return -1;
    if( slot < slots->client_top )
        return slot;
    if( slot - slots->client_top >= slots->server_count )
        return -1;
    return TORIRSSERVER_ID_SERVER_BASE + (slot - slots->client_top);
}

/**
 * The mapping a namespace's ids call for, inside a storage of `capacity`
 * slots whose client-range ceiling is `client_ceiling` (what the table allowed
 * before the mapping; `capacity` is never below it).
 *
 * With no server-only id the result is the identity up to `client_ceiling`:
 * exactly the old rule. With one, `client_top` is one past the highest
 * client-range id (and never below `client_floor`, the namespace's own lower
 * bound on it, such as the client's varp array), and the server-only ids fold
 * on after it.
 *
 * Returns 0 when the ids do not fit `capacity`; `out` is then filled with what
 * they WOULD need, so the caller can say by how much.
 */
static inline int
ToriRSServer_IdSlotsFit(
    const int32_t* ids,
    int count,
    int32_t client_floor,
    int32_t client_ceiling,
    int32_t capacity,
    struct ToriRSServerIdSlots* out)
{
    int32_t highest_client = -1;
    int32_t highest_server = -1;

    assert(count == 0 || ids);
    assert(out);
    assert(client_ceiling <= capacity);
    for( int i = 0; i < count; i++ )
    {
        if( ids[i] < 0 )
            continue;
        if( ids[i] < TORIRSSERVER_ID_SERVER_BASE )
        {
            if( ids[i] > highest_client )
                highest_client = ids[i];
        }
        else if( ids[i] - TORIRSSERVER_ID_SERVER_BASE > highest_server )
            highest_server = ids[i] - TORIRSSERVER_ID_SERVER_BASE;
    }
    if( highest_server < 0 )
    {
        *out = ToriRSServer_IdSlotsIdentity(client_ceiling);
        out->capacity = capacity;
        return highest_client < client_ceiling;
    }
    out->client_top = highest_client + 1 > client_floor ? highest_client + 1 : client_floor;
    out->server_count = highest_server + 1;
    out->capacity = capacity;
    return (int64_t)out->client_top + out->server_count <= capacity;
}

/**
 * The wire: `id` is a content id about to be written into a packet for a
 * client. A server-only record has no client counterpart -- the client cache
 * holds nothing at that id and no client field is wide enough for it -- so
 * writing one is the caller's bug, and it stops here (docs/PACK_REVCONFIG.md,
 * "The wire"). -1 and other negatives (the protocol's "none") pass. Where
 * server-only ids start is per namespace (ToriRSServer_ContentServerOnlyBase),
 * so the field's namespace comes with it.
 */
#define TORIRSSERVER_WIRE_CLIENT_ID(kind, id) ToriRSServer_WireClientId((kind), (id))

/**
 * The mapping for a table with no ceiling of its own, sized to exactly the
 * records a loader holds: client-range ids keep their number, server-only ids
 * fold on after the highest of them. The table is
 * ToriRSServer_IdSlotsUsed(out) long. A loader that indexed `table[id]` with
 * `id < highest + 1` indexes `table[ToriRSServer_IdSlot(out, id)]`, which is
 * the same slot for every client-range id.
 */
static inline void
ToriRSServer_IdSlotsDense(
    const int32_t* ids,
    int count,
    struct ToriRSServerIdSlots* out)
{
    int32_t highest_client = -1;
    int fits;

    assert(count == 0 || ids);
    assert(out);
    fits = ToriRSServer_IdSlotsFit(ids, count, 0, INT32_MAX, INT32_MAX, out);
    assert(fits);
    (void)fits;
    if( out->server_count > 0 )
        return;
    for( int i = 0; i < count; i++ )
        if( ids[i] > highest_client )
            highest_client = ids[i];
    out->client_top = highest_client + 1;
}

/**
 * The same mapping, built one id at a time, for a loader whose records arrive
 * in ascending id order (ToriRSServer_ServPackEachRecord): every client-range
 * id comes before every server-only one, so `client_top` is final by the time
 * the first server-only id arrives. Start from a zeroed struct. Returns the
 * slot `id` occupies; the table behind the mapping must then hold
 * ToriRSServer_IdSlotsUsed(slots) entries. `capacity` is not used here.
 */
static inline int32_t
ToriRSServer_IdSlotsAppend(
    struct ToriRSServerIdSlots* slots,
    int32_t id)
{
    assert(slots);
    assert(id >= 0);
    if( id < TORIRSSERVER_ID_SERVER_BASE )
    {
        /* Ascending: a client-range id after a server-only one would move
         * every server-only slot already handed out. */
        assert(slots->server_count == 0);
        if( id >= slots->client_top )
            slots->client_top = id + 1;
        return id;
    }
    if( id - TORIRSSERVER_ID_SERVER_BASE >= slots->server_count )
        slots->server_count = id - TORIRSSERVER_ID_SERVER_BASE + 1;
    return slots->client_top + (id - TORIRSSERVER_ID_SERVER_BASE);
}

#endif
