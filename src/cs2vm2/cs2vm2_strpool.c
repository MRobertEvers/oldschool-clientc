#include "telemetry/telemetry.h"
#include "cs2vm2_strpool.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct CS2VM2_StrPoolBlock
{
    struct CS2VM2_StrPoolBlock* next;
    size_t capacity;
    size_t used;
    char data[];
};

static struct CS2VM2_StrPoolBlock*
strpool_block_new(
    struct CS2VM2_StrPool* pool,
    size_t capacity)
{
    struct CS2VM2_StrPoolBlock* block = ToriMem_Alloc(ToriMem_Script(), sizeof(*block) + capacity);

    block->next = NULL;
    block->capacity = capacity;
    block->used = 0;

    pool->block_count++;
    pool->bytes_reserved += capacity;
    return block;
}

void
CS2VM2_StrPool_Init(struct CS2VM2_StrPool* pool)
{
    assert(pool);
    memset(pool, 0, sizeof(*pool));
}

/* TORIRS_CS2_STRPOOL_DEBUG=1: one line per reset with what the finished script
 * spent, to spot a script whose string churn is out of hand. */
static int
strpool_debug(void)
{
    static int cached = -1;
    if( cached < 0 )
        cached = ToriTelemetry_DebugEnv("TORIRS_CS2_STRPOOL_DEBUG") ? 1 : 0;
    return cached;
}

void
CS2VM2_StrPool_Reset(struct CS2VM2_StrPool* pool)
{
    assert(pool);

    if( strpool_debug() && pool->alloc_count > 0 )
        TORIRS_LOG("CS2 strpool reset: %d strings, %zu bytes in %d block(s) (peak %zu)\n",
            pool->alloc_count,
            pool->bytes_used,
            pool->block_count,
            pool->bytes_peak);

    /* Retain the first regular block for the next script; oversize blocks (which
     * exist because one string needed them) are not worth holding on to. */
    struct CS2VM2_StrPoolBlock* keep = NULL;
    struct CS2VM2_StrPoolBlock* block = pool->blocks;
    while( block )
    {
        struct CS2VM2_StrPoolBlock* next = block->next;
        if( !keep && block->capacity == CS2VM2_STRPOOL_BLOCK_BYTES )
        {
            keep = block;
            keep->used = 0;
            keep->next = NULL;
        }
        else
        {
            ToriMem_Free(ToriMem_Script(), block);
        }
        block = next;
    }

    pool->blocks = keep;
    pool->block_count = keep ? 1 : 0;
    pool->bytes_reserved = keep ? keep->capacity : 0;
    pool->bytes_used = 0;
    pool->alloc_count = 0;
    pool->reset_count++;
}

void
CS2VM2_StrPool_Free(struct CS2VM2_StrPool* pool)
{
    assert(pool);

    struct CS2VM2_StrPoolBlock* block = pool->blocks;
    while( block )
    {
        struct CS2VM2_StrPoolBlock* next = block->next;
        ToriMem_Free(ToriMem_Script(), block);
        block = next;
    }

    size_t peak = pool->bytes_peak;
    CS2VM2_StrPool_Init(pool);
    pool->bytes_peak = peak;
}

struct CS2VM2_Str*
CS2VM2_StrPool_Alloc(
    struct CS2VM2_StrPool* pool,
    size_t len)
{
    assert(pool);
    assert(len <= UINT32_MAX);

    /* The struct, the text and its NUL, rounded up so the next is aligned. */
    size_t const align = _Alignof(struct CS2VM2_Str);
    size_t const need = (sizeof(struct CS2VM2_Str) + len + 1u + (align - 1u)) & ~(align - 1u);
    struct CS2VM2_StrPoolBlock* block = pool->blocks;

    if( need > CS2VM2_STRPOOL_BLOCK_BYTES )
    {
        /* Oversize: an exact-fit block of its own, spliced in *behind* the head
         * so the head keeps serving the small allocations that follow. */
        struct CS2VM2_StrPoolBlock* big = strpool_block_new(pool, need);
        if( block )
        {
            big->next = block->next;
            block->next = big;
        }
        else
        {
            pool->blocks = big;
        }
        block = big;
    }
    else if( !block || block->capacity - block->used < need )
    {
        block = strpool_block_new(pool, CS2VM2_STRPOOL_BLOCK_BYTES);
        block->next = pool->blocks;
        pool->blocks = block;
    }

    struct CS2VM2_Str* out = (struct CS2VM2_Str*)(void*)(block->data + block->used);
    block->used += need;
    out->len = (uint32_t)len;
    out->cap = (uint32_t)len;
    out->text[len] = '\0';

    pool->bytes_used += need;
    if( pool->bytes_used > pool->bytes_peak )
        pool->bytes_peak = pool->bytes_used;
    pool->alloc_count++;
    return out;
}

struct CS2VM2_Str*
CS2VM2_StrPool_Dup(
    struct CS2VM2_StrPool* pool,
    char const* text)
{
    assert(pool);
    assert(text);
    return CS2VM2_StrPool_DupLen(pool, text, strlen(text));
}

struct CS2VM2_Str*
CS2VM2_StrPool_DupLen(
    struct CS2VM2_StrPool* pool,
    char const* text,
    size_t len)
{
    assert(pool);
    assert(text);

    struct CS2VM2_Str* out = CS2VM2_StrPool_Alloc(pool, len);
    if( len > 0 )
        memcpy(out->text, text, len);
    return out;
}

struct CS2VM2_Str*
CS2VM2_StrPool_VFmt(
    struct CS2VM2_StrPool* pool,
    char const* fmt,
    va_list args)
{
    assert(pool);
    assert(fmt);

    /* Format once into a scratch buffer: that both measures the result and, for
     * the common short case, produces it — so only long strings format twice. */
    char scratch[256];
    va_list retry;
    va_copy(retry, args);
    int len = vsnprintf(scratch, sizeof(scratch), fmt, args);
    if( len < 0 )
    {
        va_end(retry);
        return CS2VM2_StrPool_Empty(pool);
    }

    struct CS2VM2_Str* out = CS2VM2_StrPool_Alloc(pool, (size_t)len);
    if( (size_t)len < sizeof(scratch) )
        memcpy(out->text, scratch, (size_t)len);
    else
        (void)vsnprintf(out->text, (size_t)len + 1u, fmt, retry);
    va_end(retry);
    return out;
}

struct CS2VM2_Str*
CS2VM2_StrPool_Fmt(
    struct CS2VM2_StrPool* pool,
    char const* fmt,
    ...)
{
    va_list args;
    va_start(args, fmt);
    struct CS2VM2_Str* out = CS2VM2_StrPool_VFmt(pool, fmt, args);
    va_end(args);
    return out;
}

struct CS2VM2_Str*
CS2VM2_StrPool_Empty(struct CS2VM2_StrPool* pool)
{
    return CS2VM2_StrPool_Alloc(pool, 0);
}
