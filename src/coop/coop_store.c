#include "coop/coop_store.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct CoopAsked
{
    uint64_t key;
    /* The loops to answer, a bit each. */
    uint32_t loops;
};

void
CoopStore_Init(struct CoopStore* store)
{
    assert(store);
    memset(store, 0, sizeof(*store));
}

void
CoopStore_Ask(
    struct CoopStore* store,
    int loop,
    struct CoopMsg ask)
{
    uint64_t const* keys;

    assert(store);
    assert(loop >= 0);
    assert(loop < 32);
    assert(ask.type == COOP_MSG_ASK);
    assert(ask.parcel);
    assert(ask.arg > 0);
    keys = COOP_PARCEL_READ_ROOT(ask.parcel, uint64_t);
    for( int i = 0; i < ask.arg; i++ )
    {
        struct CoopAsked* asked = CoopIdMap_Get(&store->asked, keys[i]);

        if( !asked )
        {
            asked = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*asked));
            assert(asked);
            asked->key = keys[i];
            CoopIdMap_Put(&store->asked, keys[i], asked);
            CoopPort_Put(&store->to_platform, (struct CoopMsg){ .type = COOP_MSG_FETCH, .key = keys[i] });
        }
        asked->loops |= 1u << loop;
    }
    CoopParcel_Free(ask.parcel);
}

void
CoopStore_Arrive(
    struct CoopStore* store,
    uint64_t key,
    enum CoopStatus status,
    struct CoopParcel* parcel)
{
    struct CoopAsked* asked;

    assert(store);
    assert((status == COOP_OK) == (parcel != NULL));
    asked = CoopIdMap_Get(&store->asked, key);
    /* Only what was sent for arrives, and once. */
    assert(asked);
    for( int loop = 0; loop < 32; loop++ )
    {
        if( !(asked->loops >> loop & 1u) )
            continue;
        CoopPort_Put(&store->to_loop,
            (struct CoopMsg){ .type = COOP_MSG_ANSWER,
                .loop = loop,
                .key = key,
                .status = status,
                .parcel = parcel ? CoopParcel_Hold(parcel) : NULL });
    }
    CoopParcel_Free(parcel);
    CoopIdMap_Remove(&store->asked, key);
    ToriMem_Free(ToriMem_Assets(), asked);
}

void
CoopStore_LoopLost(
    struct CoopStore* store,
    int loop)
{
    struct CoopAsked* asked;
    int at = 0;

    assert(store);
    assert(loop > 0);
    assert(loop < 32);
    while( (asked = CoopIdMap_Each(&store->asked, &at)) )
        asked->loops &= ~(1u << loop);
}

void
CoopStore_Clear(struct CoopStore* store)
{
    struct CoopAsked* asked;
    int at = 0;

    assert(store);
    while( (asked = CoopIdMap_Each(&store->asked, &at)) )
        ToriMem_Free(ToriMem_Assets(), asked);
    CoopIdMap_Clear(&store->asked);
    CoopPort_Clear(&store->to_loop);
    CoopPort_Clear(&store->to_platform);
}
