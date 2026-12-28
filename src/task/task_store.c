#include "task/task_store.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct TaskAsked
{
    uint64_t key;
    /* The loops to answer, a bit each. */
    uint32_t loops;
    int urgent;
    /* In a list of `unread`. */
    int unread;
    struct TaskAsked* prev;
    struct TaskAsked* next;
};

void
TaskStore_Init(struct TaskStore* store)
{
    assert(store);
    memset(store, 0, sizeof(*store));
}

static void
unread_add(
    struct TaskStore* store,
    struct TaskAsked* asked)
{
    struct TaskAskedList* const list = &store->unread[asked->urgent];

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
    struct TaskStore* store,
    struct TaskAsked* asked)
{
    struct TaskAskedList* const list = &store->unread[asked->urgent];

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
TaskStore_Ask(
    struct TaskStore* store,
    int loop,
    struct TaskMsg ask)
{
    uint64_t const* keys;

    assert(store);
    assert(loop >= 0);
    assert(loop < 32);
    assert(ask.type == TASK_MSG_ASK);
    assert(ask.parcel);
    assert(ask.arg > 0);
    keys = TASK_PARCEL_READ_ROOT(ask.parcel, uint64_t);
    store->asks += ask.arg;
    for( int i = 0; i < ask.arg; i++ )
    {
        struct TaskAsked* asked;

        if( keys[i] & TASK_KEY_SHELF )
        {
            struct TaskParcel* const shelved = TaskIdMap_Get(&store->shelf, keys[i]);

            TaskPort_Put(
                &store->to_loop,
                (struct TaskMsg){ .type = TASK_MSG_ANSWER,
                                  .loop = loop,
                                  .key = keys[i],
                                  .status = shelved ? TASK_OK : TASK_ABSENT,
                                  .parcel = shelved ? TaskParcel_Hold(shelved) : NULL });
            continue;
        }
        asked = TaskIdMap_Get(&store->asked, keys[i]);
        if( !asked )
        {
            asked = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*asked));
            assert(asked);
            asked->key = keys[i];
            asked->urgent = ask.urgent;
            TaskIdMap_Put(&store->asked, keys[i], asked);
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
    TaskParcel_Free(ask.parcel);
}

int
TaskStore_Unread(
    struct TaskStore const* store,
    int urgent)
{
    int count = 0;

    assert(store);
    for( struct TaskAsked const* asked = store->unread[urgent ? 1 : 0].first; asked; asked = asked->next )
        count++;
    return count;
}

int
TaskStore_NextRead(
    struct TaskStore* store,
    int urgent,
    uint64_t* key)
{
    struct TaskAsked* asked;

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
TaskStore_OnlyHere(
    struct TaskStore const* store,
    uint64_t key)
{
    struct TaskAsked const* asked;

    assert(store);
    asked = TaskIdMap_Get(&store->asked, key);
    assert(asked);
    return asked->loops == 1u;
}

void
TaskStore_Arrive(
    struct TaskStore* store,
    uint64_t key,
    enum TaskStatus status,
    struct TaskParcel* parcel)
{
    struct TaskAsked* asked;

    assert(store);
    assert((status == TASK_OK) == (parcel != NULL));
    asked = TaskIdMap_Get(&store->asked, key);
    /* Only what was sent for arrives, and once. */
    assert(asked);
    assert(!asked->unread);
    for( int loop = 0; loop < 32; loop++ )
    {
        if( !(asked->loops >> loop & 1u) )
            continue;
        TaskPort_Put(&store->to_loop,
            (struct TaskMsg){ .type = TASK_MSG_ANSWER,
                .loop = loop,
                .key = key,
                .status = status,
                .parcel = parcel ? TaskParcel_Hold(parcel) : NULL });
    }
    TaskParcel_Free(parcel);
    TaskIdMap_Remove(&store->asked, key);
    ToriMem_Free(ToriMem_Assets(), asked);
}

void
TaskStore_Shelve(
    struct TaskStore* store,
    uint64_t key,
    struct TaskParcel* parcel)
{
    assert(store);
    assert(parcel);
    assert(key & TASK_KEY_SHELF);
    assert(!TaskIdMap_Get(&store->shelf, key));
    TaskIdMap_Put(&store->shelf, key, parcel);
}

void
TaskStore_Unshelve(
    struct TaskStore* store,
    uint64_t key)
{
    struct TaskParcel* parcel;

    assert(store);
    parcel = TaskIdMap_Get(&store->shelf, key);
    assert(parcel);
    TaskIdMap_Remove(&store->shelf, key);
    TaskParcel_Free(parcel);
}

void
TaskStore_LoopLost(
    struct TaskStore* store,
    int loop)
{
    struct TaskAsked* asked;
    int at = 0;

    assert(store);
    assert(loop > 0);
    assert(loop < 32);
    while( (asked = TaskIdMap_Each(&store->asked, &at)) )
        asked->loops &= ~(1u << loop);
}

void
TaskStore_Clear(struct TaskStore* store)
{
    struct TaskAsked* asked;
    struct TaskParcel* shelved;
    int at = 0;

    assert(store);
    while( (asked = TaskIdMap_Each(&store->asked, &at)) )
        ToriMem_Free(ToriMem_Assets(), asked);
    TaskIdMap_Clear(&store->asked);
    at = 0;
    while( (shelved = TaskIdMap_Each(&store->shelf, &at)) )
        TaskParcel_Free(shelved);
    TaskIdMap_Clear(&store->shelf);
    TaskPort_Clear(&store->to_loop);
    memset(store, 0, sizeof(*store));
}
