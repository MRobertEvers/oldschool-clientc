#include "ui/ifstore.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/*
 * Layout (ifstore.h has the why):
 *
 *   data      the archive's bytes, the store's own copy
 *   rec[id]   (body offset << IFSTORE_GROUP_BITS) | (group + 1); 0 = no record
 *   groups    one per interface (layer), sorted by layer: its members' range
 *   members   component ids grouped by interface, stream order inside a group
 *
 * A record's layer is its group's, so no per-component layer is kept. The
 * offset gets the high 21 bits (archives up to 2 MB; 289's is 0.49 MB), the
 * group the low 11 (289 has 218 interfaces).
 */
#define IFSTORE_GROUP_BITS 11u
#define IFSTORE_GROUP_MASK ((1u << IFSTORE_GROUP_BITS) - 1u)
#define IFSTORE_MAX_BYTES (1u << (32u - IFSTORE_GROUP_BITS))

struct IfStoreGroup
{
    int32_t layer;
    uint16_t first;
    uint16_t count;
};

struct IfStore
{
    uint8_t* data;
    uint32_t size;
    const struct RSCache_Dat1ComponentForm* form;
    int count;
    uint32_t* rec;
    struct IfStoreGroup* groups;
    int group_count;
    uint16_t* members;
    int member_count;
};

static int
group_find(
    const IfStore* store,
    int layer)
{
    int lo = 0;
    int hi = store->group_count - 1;

    while( lo <= hi )
    {
        int const mid = (lo + hi) / 2;
        if( store->groups[mid].layer == layer )
            return mid;
        if( store->groups[mid].layer < layer )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

IfStore*
IfStore_NewDat1(
    const uint8_t* data,
    size_t len,
    const struct RSCache_Dat1ComponentForm* form)
{
    IfStore* store;
    int pos;
    int layer;
    int id;
    int body;
    int prev_layer;
    int distinct;
    int* fill;

    assert(data);
    assert(len >= RSCACHE_DAT1_COMPONENT_FIRST_RECORD);
    assert(len < IFSTORE_MAX_BYTES);
    assert(form);

    store = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*store));
    assert(store);
    store->data = ToriMem_Alloc(ToriMem_Assets(), len);
    assert(store->data);
    memcpy(store->data, data, len);
    store->size = (uint32_t)len;
    store->form = form;
    store->count = RSCache_Dat1ConfigComponentListPeekCount(store->data, (int)len);
    assert(store->count <= 0xFFFF);
    store->rec = ToriMem_Calloc(ToriMem_Assets(), (size_t)(store->count > 0 ? store->count : 1), sizeof(uint32_t));
    assert(store->rec);

    /* Pass 1: every record's body offset, and an upper bound on the
     * interfaces (a layer change in the stream starts a run). */
    pos = RSCACHE_DAT1_COMPONENT_FIRST_RECORD;
    layer = -1;
    prev_layer = -2;
    distinct = 0;
    while( RSCache_Dat1ComponentNext(store->data, (int)len, form, &pos, &layer, &id, &body) )
    {
        if( id < 0 || id >= store->count )
            continue;
        if( layer != prev_layer )
            distinct++;
        prev_layer = layer;
        store->rec[id] = (uint32_t)body << IFSTORE_GROUP_BITS;
        store->member_count++;
    }

    /* Pass 2: the groups, one per layer, sorted. */
    store->groups = ToriMem_Calloc(ToriMem_Assets(), (size_t)(distinct > 0 ? distinct : 1), sizeof(*store->groups));
    assert(store->groups);
    pos = RSCACHE_DAT1_COMPONENT_FIRST_RECORD;
    layer = -1;
    while( RSCache_Dat1ComponentNext(store->data, (int)len, form, &pos, &layer, &id, &body) )
    {
        int g;
        if( id < 0 || id >= store->count )
            continue;
        g = group_find(store, layer);
        if( g < 0 )
        {
            int at = store->group_count;
            /* Insertion keeps the table sorted; it is a few hundred long. */
            while( at > 0 && store->groups[at - 1].layer > layer )
            {
                store->groups[at] = store->groups[at - 1];
                at--;
            }
            store->groups[at].layer = layer;
            store->groups[at].first = 0;
            store->groups[at].count = 0;
            store->group_count++;
            assert(store->group_count <= distinct);
            g = at;
        }
        store->groups[g].count++;
    }
    assert((unsigned)store->group_count < IFSTORE_GROUP_MASK);
    assert(store->member_count <= 0xFFFF);

    /* Pass 3: the member table, grouped, stream order inside a group. */
    {
        int at = 0;
        for( int g = 0; g < store->group_count; g++ )
        {
            store->groups[g].first = (uint16_t)at;
            at += store->groups[g].count;
        }
    }
    store->members =
        ToriMem_Alloc(ToriMem_Assets(), (size_t)(store->member_count > 0 ? store->member_count : 1) * sizeof(uint16_t));
    assert(store->members);
    fill = ToriMem_Calloc(ToriMem_Assets(), (size_t)(store->group_count > 0 ? store->group_count : 1), sizeof(int));
    assert(fill);
    pos = RSCACHE_DAT1_COMPONENT_FIRST_RECORD;
    layer = -1;
    while( RSCache_Dat1ComponentNext(store->data, (int)len, form, &pos, &layer, &id, &body) )
    {
        int g;
        if( id < 0 || id >= store->count )
            continue;
        g = group_find(store, layer);
        assert(g >= 0);
        store->members[store->groups[g].first + fill[g]++] = (uint16_t)id;
        /* A later record of the same id replaces the earlier, as the decoded
         * list's slot did. */
        store->rec[id] = ((uint32_t)body << IFSTORE_GROUP_BITS) | (uint32_t)(g + 1);
    }
    ToriMem_Free(ToriMem_Assets(), fill);
    return store;
}

void
IfStore_Free(IfStore* store)
{
    if( !store )
        return;
    ToriMem_Free(ToriMem_Assets(), store->data);
    ToriMem_Free(ToriMem_Assets(), store->rec);
    ToriMem_Free(ToriMem_Assets(), store->groups);
    ToriMem_Free(ToriMem_Assets(), store->members);
    ToriMem_Free(ToriMem_Assets(), store);
}

int
IfStore_Count(const IfStore* store)
{
    assert(store);
    return store->count;
}

int
IfStore_Has(
    const IfStore* store,
    int id)
{
    assert(store);
    return id >= 0 && id < store->count && store->rec[id] != 0;
}

int
IfStore_ChildRange(
    const IfStore* store,
    int iface,
    int* first,
    int* count)
{
    int g;

    assert(store);
    assert(first);
    assert(count);
    g = group_find(store, iface);
    if( g < 0 )
    {
        *first = 0;
        *count = 0;
        return 0;
    }
    *first = store->groups[g].first;
    *count = store->groups[g].count;
    return 1;
}

int
IfStore_Member(
    const IfStore* store,
    int index)
{
    assert(store);
    assert(index >= 0);
    assert(index < store->member_count);
    return store->members[index];
}

void
IfStore_Decode(
    const IfStore* store,
    int id,
    IfDef* out)
{
    uint32_t rec;

    assert(store);
    assert(out);
    assert(IfStore_Has(store, id));
    rec = store->rec[id];
    RSCache_Dat1ComponentViewRead(
        out,
        store->data,
        (int)store->size,
        (int)(rec >> IFSTORE_GROUP_BITS),
        id,
        store->groups[(rec & IFSTORE_GROUP_MASK) - 1].layer,
        store->form);
}

char*
IfDef_StrCopy(
    struct RSCache_Dat1ComponentStr str,
    char* buf,
    size_t cap)
{
    size_t n;

    assert(buf);
    assert(cap > 0);
    n = str.p ? (size_t)str.len : 0;
    if( n > cap - 1 )
        n = cap - 1;
    if( n )
        memcpy(buf, str.p, n);
    buf[n] = '\0';
    return buf;
}

size_t
IfStore_Bytes(const IfStore* store)
{
    assert(store);
    return sizeof(*store) + store->size + (size_t)store->count * sizeof(uint32_t) +
           (size_t)store->group_count * sizeof(struct IfStoreGroup) +
           (size_t)store->member_count * sizeof(uint16_t);
}
