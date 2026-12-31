#include "modelfacts/modelfacts.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* A table grown for one id takes this many at least. */
#define MODELFACTS_GROW 4096

static size_t
modelfacts_bytes(int id_count)
{
    return sizeof(struct ModelFacts) + (size_t)id_count * (sizeof(int16_t) + sizeof(uint8_t));
}

static int16_t*
modelfacts_min_y(struct ModelFacts* facts)
{
    return (int16_t*)(facts + 1);
}

static uint8_t*
modelfacts_flags(struct ModelFacts* facts)
{
    return (uint8_t*)(modelfacts_min_y(facts) + facts->id_count);
}

static struct ModelFacts*
modelfacts_new(int id_count)
{
    size_t const bytes = modelfacts_bytes(id_count);
    struct ModelFacts* facts = ToriMem_Calloc(ToriMem_Assets(), 1, bytes);

    assert(facts);
    facts->magic = MODELFACTS_MAGIC;
    facts->version = MODELFACTS_VERSION;
    facts->total_bytes = (uint32_t)bytes;
    facts->id_count = id_count;
    return facts;
}

void
ModelFacts_Reserve(
    struct ModelFacts** facts,
    int id_count)
{
    struct ModelFacts* old;
    struct ModelFacts* grown;

    assert(facts);
    assert(id_count >= 0);
    old = *facts;
    if( old && old->id_count >= id_count )
        return;
    grown = modelfacts_new(id_count);
    if( old )
    {
        memcpy(
            modelfacts_min_y(grown),
            modelfacts_min_y(old),
            (size_t)old->id_count * sizeof(int16_t));
        memcpy(modelfacts_flags(grown), modelfacts_flags(old), (size_t)old->id_count);
        grown->known_count = old->known_count;
        ToriMem_Free(ToriMem_Assets(), old);
    }
    *facts = grown;
}

void
ModelFacts_Set(
    struct ModelFacts** facts,
    int id,
    bool has_vertices,
    bool has_faces,
    int min_y)
{
    uint8_t* flags;

    assert(facts);
    assert(id >= 0);
    assert(min_y >= INT16_MIN);
    assert(min_y <= INT16_MAX);
    if( !*facts || id >= (*facts)->id_count )
    {
        int const twice = *facts ? (*facts)->id_count * 2 : 0;
        int const need = id + 1 > MODELFACTS_GROW ? id + 1 : MODELFACTS_GROW;

        ModelFacts_Reserve(facts, need > twice ? need : twice);
    }
    flags = modelfacts_flags(*facts);
    if( !(flags[id] & MODELFACTS_KNOWN) )
        (*facts)->known_count++;
    flags[id] = (uint8_t)(MODELFACTS_KNOWN | (has_vertices ? MODELFACTS_VERTICES : 0) |
                          (has_faces ? MODELFACTS_FACES : 0));
    modelfacts_min_y(*facts)[id] = (int16_t)min_y;
}

/* The arrays, and how many ids they are for. */
static uint32_t
modelfacts_digest(struct ModelFacts const* facts)
{
    uint8_t const* p = (uint8_t const*)(facts + 1);
    size_t const n = modelfacts_bytes(facts->id_count) - sizeof(*facts);
    uint32_t h = 2166136261u ^ (uint32_t)facts->id_count;

    for( size_t i = 0; i < n; i++ )
        h = (h ^ p[i]) * 16777619u;
    return h;
}

void
ModelFacts_Seal(struct ModelFacts* facts)
{
    assert(facts);
    facts->digest = modelfacts_digest(facts);
}

struct ModelFacts*
ModelFacts_FromBytes(
    void const* bytes,
    size_t size)
{
    struct ModelFacts head;
    struct ModelFacts* facts;

    assert(bytes || size == 0);
    if( size < sizeof(head) )
        return NULL;
    memcpy(&head, bytes, sizeof(head));
    if( head.magic != MODELFACTS_MAGIC || head.version != MODELFACTS_VERSION || head.id_count < 0 ||
        head.total_bytes != size || modelfacts_bytes(head.id_count) != size )
        return NULL;
    facts = ToriMem_Alloc(ToriMem_Assets(), size);
    assert(facts);
    memcpy(facts, bytes, size);
    if( modelfacts_digest(facts) != facts->digest )
    {
        ToriMem_Free(ToriMem_Assets(), facts);
        return NULL;
    }
    return facts;
}

void
ModelFacts_Merge(
    struct ModelFacts** facts,
    struct ModelFacts const* from)
{
    assert(facts);
    assert(from);
    ModelFacts_Reserve(facts, from->id_count);
    for( int id = 0; id < from->id_count; id++ )
    {
        struct ModelFacts_Model const m = ModelFacts_Get(from, id);

        if( (m.flags & MODELFACTS_KNOWN) && !ModelFacts_Get(*facts, id).flags )
            ModelFacts_Set(
                facts, id, m.flags & MODELFACTS_VERTICES, m.flags & MODELFACTS_FACES, m.min_y);
    }
}

void
ModelFacts_Free(struct ModelFacts* facts)
{
    ToriMem_Free(ToriMem_Assets(), facts);
}
