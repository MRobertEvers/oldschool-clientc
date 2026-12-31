#include "trspk_ibo.h"
#include "../trspk_alloc.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t TRSPK_IBOCHAIN_INITIAL_CAPACITY = 4096;

static void
trspk_ibo_free_indices(struct TRSPK_IBO* ibo)
{
    if( ibo == NULL )
    {
        return;
    }

    switch( ibo->index_format )
    {
    case TRSPK_INDEX_FORMAT_U16:
        TRSPK_FREE(ibo->indices.as_u16);
        ibo->indices.as_u16 = NULL;
        break;
    case TRSPK_INDEX_FORMAT_U32:
        TRSPK_FREE(ibo->indices.as_u32);
        ibo->indices.as_u32 = NULL;
        break;
    default:
        break;
    }
}

static bool
trspk_ibo_alloc_indices(
    struct TRSPK_IBO* ibo,
    uint32_t capacity)
{
    switch( ibo->index_format )
    {
    case TRSPK_INDEX_FORMAT_U16:
        ibo->indices.as_u16 = (uint16_t*)TRSPK_MALLOC(sizeof(uint16_t) * capacity);
        return ibo->indices.as_u16 != NULL;
    case TRSPK_INDEX_FORMAT_U32:
        ibo->indices.as_u32 = (uint32_t*)TRSPK_MALLOC(sizeof(uint32_t) * capacity);
        return ibo->indices.as_u32 != NULL;
    default:
        return false;
    }
}

static bool
trspk_ibo_grow_indices(
    struct TRSPK_IBO* ibo,
    uint32_t new_capacity)
{
    switch( ibo->index_format )
    {
    case TRSPK_INDEX_FORMAT_U16:
    {
        uint16_t* grown = (uint16_t*)TRSPK_REALLOC(ibo->indices.as_u16, sizeof(uint16_t) * new_capacity);
        if( grown == NULL )
        {
            return false;
        }
        ibo->indices.as_u16 = grown;
        return true;
    }
    case TRSPK_INDEX_FORMAT_U32:
    {
        uint32_t* grown = (uint32_t*)TRSPK_REALLOC(ibo->indices.as_u32, sizeof(uint32_t) * new_capacity);
        if( grown == NULL )
        {
            return false;
        }
        ibo->indices.as_u32 = grown;
        return true;
    }
    default:
        return false;
    }
}

static struct TRSPK_IBOChainNode*
trspk_ibochain_node_create(
    enum TRSPK_IndexFormat index_format,
    uint32_t group,
    uint32_t offset)
{
    struct TRSPK_IBOChainNode* node =
        (struct TRSPK_IBOChainNode*)TRSPK_MALLOC(sizeof(struct TRSPK_IBOChainNode));
    assert(node != NULL);

    memset(node, 0, sizeof(struct TRSPK_IBOChainNode));

    node->group = group;
    node->ibo.offset = offset;
    node->ibo.index_format = index_format;

    return node;
}

struct TRSPK_IBO*
trspk_ibo_create(
    uint32_t index_count,
    enum TRSPK_IndexFormat index_format)
{
    struct TRSPK_IBO* ibo = (struct TRSPK_IBO*)TRSPK_MALLOC(sizeof(struct TRSPK_IBO));
    assert(ibo != NULL);

    memset(ibo, 0, sizeof(struct TRSPK_IBO));

    ibo->index_count = index_count;
    ibo->index_format = index_format;

    const bool allocated = trspk_ibo_alloc_indices(ibo, index_count);
    assert(allocated);

    return ibo;
}

void
trspk_ibo_free(struct TRSPK_IBO* ibo)
{
    if( ibo == NULL )
    {
        return;
    }

    trspk_ibo_free_indices(ibo);
    TRSPK_FREE(ibo);
}

bool
trspk_ibo_reserve(
    struct TRSPK_IBO* ibo,
    uint32_t index_count)
{
    assert(ibo);

    if( index_count == 0u )
        return true;

    if( index_count <= ibo->index_count )
        return true;

    uint32_t new_capacity = ibo->index_count ? ibo->index_count : 1u;
    while( new_capacity < index_count )
        new_capacity *= 2u;

    if( !trspk_ibo_grow_indices(ibo, new_capacity) )
        return false;

    ibo->index_count = new_capacity;
    return true;
}

struct TRSPK_IBOChain*
trspk_ibochain_create(enum TRSPK_IndexFormat index_format)
{
    struct TRSPK_IBOChain* chain = (struct TRSPK_IBOChain*)TRSPK_MALLOC(sizeof(struct TRSPK_IBOChain));
    assert(chain != NULL);

    memset(chain, 0, sizeof(struct TRSPK_IBOChain));
    chain->index_format = index_format;
    chain->all.index_format = index_format;
    chain->capacity = TRSPK_IBOCHAIN_INITIAL_CAPACITY;

    const bool allocated = trspk_ibo_alloc_indices(&chain->all, chain->capacity);
    assert(allocated);

    return chain;
}

void
trspk_ibochain_free(struct TRSPK_IBOChain* chain)
{
    if( chain == NULL )
        return;

    struct TRSPK_IBOChainNode* node = chain->head;
    while( node != NULL )
    {
        struct TRSPK_IBOChainNode* next = node->next;
        TRSPK_FREE(node);
        node = next;
    }

    node = chain->free_head;
    while( node != NULL )
    {
        struct TRSPK_IBOChainNode* next = node->next;
        TRSPK_FREE(node);
        node = next;
    }

    trspk_ibo_free_indices(&chain->all);
    TRSPK_FREE(chain);
}

void
trspk_ibochain_reset(struct TRSPK_IBOChain* chain)
{
    assert(chain);
    if( chain->head == NULL )
        return;

    /* Splice the entire live list onto the free pool in O(1). */
    chain->tail->next = chain->free_head;
    chain->free_head = chain->head;
    chain->head = NULL;
    chain->tail = NULL;
    chain->all.index_count = 0u;
}

static struct TRSPK_IBOChainNode*
trspk_ibochain_acquire_node(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset)
{
    if( chain->free_head != NULL )
    {
        struct TRSPK_IBOChainNode* node = chain->free_head;
        chain->free_head = node->next;
        node->group = group;
        node->ibo.offset = offset;
        node->ibo.index_count = 0u;
        node->next = NULL;
        return node;
    }

    return trspk_ibochain_node_create(chain->index_format, group, offset);
}

/* A node's piece of `all`, which begins at `first`. */
static void
trspk_ibochain_node_set_indices(
    struct TRSPK_IBOChain const* chain,
    struct TRSPK_IBOChainNode* node,
    uint32_t first)
{
    if( chain->index_format == TRSPK_INDEX_FORMAT_U16 )
        node->ibo.indices.as_u16 = chain->all.indices.as_u16 + first;
    else
        node->ibo.indices.as_u32 = chain->all.indices.as_u32 + first;
}

static void
trspk_ibochain_ensure_tail_node(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset)
{
    if( chain->tail != NULL && chain->tail->group == group && chain->tail->ibo.offset == offset )
        return;

    struct TRSPK_IBOChainNode* node = trspk_ibochain_acquire_node(chain, group, offset);
    trspk_ibochain_node_set_indices(chain, node, chain->all.index_count);

    if( chain->tail != NULL )
        chain->tail->next = node;
    else
        chain->head = node;

    chain->tail = node;
}

static void
trspk_ibochain_ensure_capacity(
    struct TRSPK_IBOChain* chain,
    uint32_t index_count)
{
    const uint32_t needed = chain->all.index_count + index_count;
    if( needed <= chain->capacity )
    {
        return;
    }

    uint32_t new_capacity = chain->capacity;
    while( new_capacity < needed )
    {
        new_capacity *= 2u;
    }

    const bool grown = trspk_ibo_grow_indices(&chain->all, new_capacity);
    assert(grown);
    chain->capacity = new_capacity;

    /* It may lie elsewhere now. */
    uint32_t first = 0u;
    for( struct TRSPK_IBOChainNode* node = chain->head; node != NULL; node = node->next )
    {
        trspk_ibochain_node_set_indices(chain, node, first);
        first += node->ibo.index_count;
    }
}

static void
trspk_ibochain_append_u16(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset,
    const uint16_t* indices,
    uint32_t index_count)
{
    assert(chain != NULL);
    assert(chain->index_format == TRSPK_INDEX_FORMAT_U16);
    assert(indices != NULL || index_count == 0u);

    if( index_count == 0u )
    {
        return;
    }

    trspk_ibochain_ensure_tail_node(chain, group, offset);
    trspk_ibochain_ensure_capacity(chain, index_count);

    struct TRSPK_IBOChainNode* tail = chain->tail;
    memcpy(
        tail->ibo.indices.as_u16 + tail->ibo.index_count, indices, sizeof(uint16_t) * index_count);
    tail->ibo.index_count += index_count;
    chain->all.index_count += index_count;
}

static void
trspk_ibochain_append_u32(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset,
    const uint32_t* indices,
    uint32_t index_count)
{
    assert(chain != NULL);
    assert(chain->index_format == TRSPK_INDEX_FORMAT_U32);
    assert(indices != NULL || index_count == 0u);

    if( index_count == 0u )
    {
        return;
    }

    trspk_ibochain_ensure_tail_node(chain, group, offset);
    trspk_ibochain_ensure_capacity(chain, index_count);

    struct TRSPK_IBOChainNode* tail = chain->tail;
    memcpy(
        tail->ibo.indices.as_u32 + tail->ibo.index_count, indices, sizeof(uint32_t) * index_count);
    tail->ibo.index_count += index_count;
    chain->all.index_count += index_count;
}

void
trspk_ibochain_push16(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset,
    const uint16_t* indices,
    uint32_t index_count)
{
    trspk_ibochain_append_u16(chain, group, offset, indices, index_count);
}

void
trspk_ibochain_push32(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset,
    const uint32_t* indices,
    uint32_t index_count)
{
    trspk_ibochain_append_u32(chain, group, offset, indices, index_count);
}

void
trspk_ibochain_pushs16(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset,
    const int16_t* indices,
    uint32_t index_count)
{
    trspk_ibochain_append_u16(chain, group, offset, (const uint16_t*)indices, index_count);
}

void
trspk_ibochain_pushs32(
    struct TRSPK_IBOChain* chain,
    uint32_t group,
    uint32_t offset,
    const int32_t* indices,
    uint32_t index_count)
{
    trspk_ibochain_append_u32(chain, group, offset, (const uint32_t*)indices, index_count);
}
