/*
 * Shared parts of the framemap forms (framemap_v1.c .. framemap_v3.c).
 *
 * A framemap is a fixed sequence of column blocks; the forms differ only in
 * which optional blocks sit between the type list and the group lengths. Each
 * block is a part here, and each form lists its blocks in order. The bodies are
 * the pre-forms codec (src/datatypes/dat2_framemap.c at 290fbfdb), except that
 * a file cut short is a decode failure (NULL; F4: it decoded as zeros), and
 * encode refuses (0) a value a column cannot carry instead of asserting in the
 * writer (D3).
 */

#include "anim_forms.h"

#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"
#include "../../datatypes/dat2_framemap.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* --- decode -------------------------------------------------------------- */

/** The transform count and type list, and the zeroed group arrays. */
static struct RSCache_Dat2Framemap*
framemap_head_get(
    int id,
    struct RSCache_Buffer* buffer)
{
    struct RSCache_Dat2Framemap* def = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2Framemap));
    assert(def);
    memset(def, 0, sizeof(struct RSCache_Dat2Framemap));

    def->id = id;
    def->length = g1(buffer);
    def->types = RSCACHE_MALLOC((size_t)def->length * sizeof(int));
    def->bone_groups = RSCACHE_MALLOC((size_t)def->length * sizeof(int*));
    def->bone_groups_lengths = RSCACHE_MALLOC((size_t)def->length * sizeof(int));
    if( def->length > 0 )
    {
        assert(def->types);
        assert(def->bone_groups);
        assert(def->bone_groups_lengths);
        memset(def->types, 0, (size_t)def->length * sizeof(int));
        memset(def->bone_groups, 0, (size_t)def->length * sizeof(int*));
        memset(def->bone_groups_lengths, 0, (size_t)def->length * sizeof(int));
    }

    for( int i = 0; i < def->length; i++ )
        def->types[i] = g1(buffer);
    return def;
}

/** RS2 481+: a transform_actor byte per transform. */
static void
framemap_actor_get(
    struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    def->has_transform_actor = true;
    def->transform_actor = RSCACHE_MALLOC((size_t)def->length);
    if( def->length > 0 )
        assert(def->transform_actor);
    for( int i = 0; i < def->length; i++ )
        def->transform_actor[i] = (uint8_t)g1(buffer);
}

/** RS2 530+: a u16 mask per transform. */
static void
framemap_masks_get(
    struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    def->has_masks = true;
    def->masks = RSCACHE_MALLOC((size_t)def->length * sizeof(uint16_t));
    if( def->length > 0 )
        assert(def->masks);
    for( int i = 0; i < def->length; i++ )
        def->masks[i] = (uint16_t)g2_12(buffer);
}

/** The group lengths, then every group's bone indices. */
static void
framemap_groups_get(
    struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    for( int i = 0; i < def->length; i++ )
    {
        int group_length = g1(buffer);
        def->bone_groups_lengths[i] = group_length;
        def->bone_groups[i] = RSCACHE_MALLOC((size_t)group_length * sizeof(int));
        if( group_length > 0 )
        {
            assert(def->bone_groups[i]);
            memset(def->bone_groups[i], 0, (size_t)group_length * sizeof(int));
        }
    }

    for( int i = 0; i < def->length; i++ )
    {
        for( int j = 0; j < def->bone_groups_lengths[i]; j++ )
            def->bone_groups[i][j] = g1(buffer);
    }
}

/** Whatever follows the groups (a skeletal base, or a modern pad), verbatim. */
static void
framemap_tail_get(
    struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    if( buffer->position < buffer->size )
    {
        def->tail_size = (int)(buffer->size - buffer->position);
        def->tail = RSCACHE_MALLOC((size_t)def->tail_size);
        assert(def->tail);
        memcpy(def->tail, buffer->data + buffer->position, (size_t)def->tail_size);
        buffer->position = buffer->size;
    }
}

/** NULL, and the record freed, when any read above ran short (F4). */
static struct RSCache_Dat2Framemap*
framemap_decode_end(
    struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    if( RSCache_BufferShortRead(buffer) )
    {
        RSCache_Dat2FramemapFree(def);
        return NULL;
    }
    return def;
}

/* --- encode -------------------------------------------------------------- */

/** Bytes every layout writes: count, types, group lengths, groups, tail. */
static uint32_t
framemap_bound_common(const struct RSCache_Dat2Framemap* def)
{
    assert(def);
    uint32_t total = 1u + (uint32_t)def->length * 2u;
    for( int i = 0; i < def->length; i++ )
        total += (uint32_t)def->bone_groups_lengths[i];
    if( def->tail_size > 0 )
        total += (uint32_t)def->tail_size;
    return total;
}

/** The checks every layout makes before writing. */
static bool
framemap_encode_ok(
    const struct RSCache_Dat2Framemap* def,
    uint8_t* out,
    uint32_t out_capacity,
    uint32_t bound)
{
    assert(def);
    assert(out);
    if( def->tail_size > 0 && !def->tail )
        return false;
    return out_capacity >= bound;
}

static void
framemap_head_put(
    const struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    p1(buffer, def->length);
    for( int i = 0; i < def->length; i++ )
        p1(buffer, def->types[i]);
}

static void
framemap_actor_put(
    const struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    for( int i = 0; i < def->length; i++ )
        p1(buffer, def->transform_actor[i]);
}

static void
framemap_masks_put(
    const struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    for( int i = 0; i < def->length; i++ )
        p2_12(buffer, def->masks[i]);
}

static void
framemap_groups_put(
    const struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    for( int i = 0; i < def->length; i++ )
        p1(buffer, def->bone_groups_lengths[i]);
    for( int i = 0; i < def->length; i++ )
    {
        for( int j = 0; j < def->bone_groups_lengths[i]; j++ )
            p1(buffer, def->bone_groups[i][j]);
    }
}

/** The tail verbatim. The caller has checked capacity against the bound. */
static void
framemap_tail_put(
    const struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    if( def->tail_size > 0 )
        pdata(buffer, def->tail, def->tail_size);
}

typedef void (*framemap_put_fn)(
    const struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer);

/** Write with `put` once into a fits probe (rsbuffer.h "Writers"), and for real
 *  only when every column value fits: 0 otherwise (D3). */
static uint32_t
framemap_put_checked(
    const struct RSCache_Dat2Framemap* def,
    uint8_t* out,
    uint32_t out_capacity,
    framemap_put_fn put)
{
    struct RSCache_Buffer probe;
    RSCache_BufferInitProbe(&probe);
    put(def, &probe);
    bool fits = !RSCache_BufferUnfit(&probe);
    RSCache_BufferRelease(&probe);
    if( !fits )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    put(def, &buffer);
    return buffer.position;
}
