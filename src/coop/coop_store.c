#include "coop/coop_store.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct CoopAsked
{
    uint64_t key;
    /* The loops to answer, a bit each. */
    uint32_t loops;
    int urgent;
    /* In a list of `unread`. */
    int unread;
    struct CoopAsked* prev;
    struct CoopAsked* next;
};

void
CoopStore_Init(struct CoopStore* store)
{
    assert(store);
    memset(store, 0, sizeof(*store));
}

static void
unread_add(
    struct CoopStore* store,
    struct CoopAsked* asked)
{
    struct CoopAskedList* const list = &store->unread[asked->urgent];

    asked->unread = 1;
    asked->next = NULL;
    asked->prev = list->last;
    if( list->last )
        list->last->next = asked;
    else
        list->first = asked;
    list->last = asked;
}

static void
unread_remove(
    struct CoopStore* store,
    struct CoopAsked* asked)
{
    struct CoopAskedList* const list = &store->unread[asked->urgent];

    asked->unread = 0;
    if( asked->prev )
        asked->prev->next = asked->next;
    else
        list->first = asked->next;
    if( asked->next )
        asked->next->prev = asked->prev;
    else
        list->last = asked->prev;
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
    store->asks += ask.arg;
    for( int i = 0; i < ask.arg; i++ )
    {
        struct CoopAsked* asked;

        if( keys[i] & COOP_KEY_SHELF )
        {
            struct CoopParcel* const shelved = CoopIdMap_Get(&store->shelf, keys[i]);

            CoopPort_Put(
                &store->to_loop,
                (struct CoopMsg){ .type = COOP_MSG_ANSWER,
                                  .loop = loop,
                                  .key = keys[i],
                                  .status = shelved ? COOP_OK : COOP_ABSENT,
                                  .parcel = shelved ? CoopParcel_Hold(shelved) : NULL });
            continue;
        }
        asked = CoopIdMap_Get(&store->asked, keys[i]);
        if( !asked )
        {
            asked = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*asked));
            assert(asked);
            asked->key = keys[i];
            asked->urgent = ask.urgent;
            CoopIdMap_Put(&store->asked, keys[i], asked);
            unread_add(store, asked);
        }
        else if( ask.urgent && !asked->urgent )
        {
            /* One being read already is only marked. */
            int const unread = asked->unread;

            if( unread )
                unread_remove(store, asked);
            asked->urgent = 1;
            if( unread )
                unread_add(store, asked);
        }
        asked->loops |= 1u << loop;
    }
    CoopParcel_Free(ask.parcel);
}

int
CoopStore_Unread(
    struct CoopStore const* store,
    int urgent)
{
    int count = 0;

    assert(store);
    for( struct CoopAsked const* asked = store->unread[urgent ? 1 : 0].first; asked; asked = asked->next )
        count++;
    return count;
}

int
CoopStore_NextRead(
    struct CoopStore* store,
    int urgent,
    uint64_t* key)
{
    struct CoopAsked* asked;

    assert(store);
    assert(key);
    asked = store->unread[urgent ? 1 : 0].first;
    if( !asked )
        return 0;
    unread_remove(store, asked);
    store->reads++;
    *key = asked->key;
    return 1;
}

int
CoopStore_OnlyHere(
    struct CoopStore const* store,
    uint64_t key)
{
    struct CoopAsked const* asked;

    assert(store);
    asked = CoopIdMap_Get(&store->asked, key);
    assert(asked);
    return asked->loops == 1u;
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
    assert(!asked->unread);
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
CoopStore_Shelve(
    struct CoopStore* store,
    uint64_t key,
    struct CoopParcel* parcel)
{
    assert(store);
    assert(parcel);
    assert(key & COOP_KEY_SHELF);
    assert(!CoopIdMap_Get(&store->shelf, key));
    CoopIdMap_Put(&store->shelf, key, parcel);
}

void
CoopStore_Unshelve(
    struct CoopStore* store,
    uint64_t key)
{
    struct CoopParcel* parcel;

    assert(store);
    parcel = CoopIdMap_Get(&store->shelf, key);
    assert(parcel);
    CoopIdMap_Remove(&store->shelf, key);
    CoopParcel_Free(parcel);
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
    struct CoopParcel* shelved;
    int at = 0;

    assert(store);
    while( (asked = CoopIdMap_Each(&store->asked, &at)) )
        ToriMem_Free(ToriMem_Assets(), asked);
    CoopIdMap_Clear(&store->asked);
    at = 0;
    while( (shelved = CoopIdMap_Each(&store->shelf, &at)) )
        CoopParcel_Free(shelved);
    CoopIdMap_Clear(&store->shelf);
    CoopPort_Clear(&store->to_loop);
    memset(store, 0, sizeof(*store));
}
