/*
 * Shared parts of the frame forms (frame_v1.c, frame_v2.c).
 *
 * The two layouts differ in two places, each stated by the form as data in a
 * `struct frame_layout`, never by a revision test:
 *   - bytes ahead of the framemap id (frame_v2: one unused byte);
 *   - extra wire precision per bone type: decode shifts a component right by
 *     shift[type], encode shifts it back left (frame_v2: ORIGIN 2, TRANSLATE 2,
 *     ROTATE 4). A layout with a shift table needs the framemap to encode.
 *
 * The body is the pre-forms decoder (src/datatypes/dat2_frame.c at 290fbfdb),
 * behaviour for behaviour, including its asserts on data; the one change is
 * that the flag-stream copy is bounded by the file (the old memcpy read past a
 * file whose flag count ran over its end, before rejecting it anyway).
 */

#include "anim_forms.h"

#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"
#include "../../datatypes/dat2_frame.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

struct frame_layout
{
    /** Bytes ahead of the framemap id: skipped on decode, written as 0. */
    int lead_bytes;
    /** Extra precision bits per bone type, for types [0, shift_count). NULL:
     *  none, and encode does not need the framemap. */
    const uint8_t* shift;
    int shift_count;
};

static int
frame_layout_shift(
    const struct frame_layout* layout,
    int type)
{
    if( !layout->shift || type < 0 || type >= layout->shift_count )
        return 0;
    return layout->shift[type];
}

static struct RSCache_Dat2Frame*
frame_decode(
    int id,
    struct RSCache_Dat2Framemap* framemap,
    const uint8_t* bytes,
    int bytes_size,
    const struct frame_layout* layout)
{
    assert(framemap);
    assert(layout);

    struct RSCache_Buffer buffer_storage = {
        .data = (uint8_t*)bytes, .size = (uint32_t)bytes_size, .position = 0
    };
    struct RSCache_Buffer* buffer = &buffer_storage;

    struct RSCache_Dat2Frame* def = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2Frame));
    assert(def);
    memset(def, 0, sizeof(struct RSCache_Dat2Frame));

    def->_id = id;
    def->framemap_id = framemap->id;
    def->_framemap = framemap;
    def->showing = false;

    int header_size = 3;
    for( int i = 0; i < layout->lead_bytes; i++ )
    {
        (void)g1(buffer);
        header_size++;
    }

    int framemap_archive_index = g2_12(buffer);
    assert(framemap_archive_index == framemap->id);
    int length = g1(buffer);
    assert(length <= framemap->length && "frame flag count exceeds framemap length");

    /* The transform values follow the header and the flag stream. */
    struct RSCache_Buffer data = *buffer;
    data.position = (uint32_t)header_size + (uint32_t)length;

    int* index_frame_ids = RSCACHE_MALLOC(500 * sizeof(int));
    int* scratch_translator_x = RSCACHE_MALLOC(500 * sizeof(int));
    int* scratch_translator_y = RSCACHE_MALLOC(500 * sizeof(int));
    int* scratch_translator_z = RSCACHE_MALLOC(500 * sizeof(int));
    /* Entry count is bounded by `length` (a u8): a real entry consumes bone
     * index i and a synthesized one a distinct index below it, with last_i
     * advancing past both. */
    bool* scratch_synthesized = RSCACHE_CALLOC(500, sizeof(bool));
    assert(index_frame_ids);
    assert(scratch_translator_x);
    assert(scratch_translator_y);
    assert(scratch_translator_z);
    assert(scratch_synthesized);

    /* The flag stream verbatim, for the encoder. A file that ends inside it is
     * rejected below (the value stream cannot then end at the file's end); the
     * copy is bounded so it never reads past the file meanwhile. */
    def->flag_count = length;
    def->bone_flags = length > 0 ? RSCACHE_MALLOC((size_t)length) : NULL;
    if( length > 0 )
    {
        assert(def->bone_flags);
        if( buffer->position <= buffer->size &&
            (uint32_t)length <= buffer->size - buffer->position )
            memcpy(def->bone_flags, buffer->data + buffer->position, (size_t)length);
        else
            memset(def->bone_flags, 0, (size_t)length);
    }

    int last_i = -1;
    int index = 0;

    for( int i = 0; i < length; ++i )
    {
        int flags = g1(buffer);
        if( flags <= 0 )
            continue;

        /* A non-zero-type bone pulls in the nearest preceding type-0 bone as a
         * zero entry. */
        if( framemap->types[i] != 0 )
        {
            for( int j = i - 1; j > last_i; --j )
            {
                if( framemap->types[j] == 0 )
                {
                    index_frame_ids[index] = j;
                    scratch_translator_x[index] = 0;
                    scratch_translator_y[index] = 0;
                    scratch_translator_z[index] = 0;
                    scratch_synthesized[index] = true;
                    ++index;
                    break;
                }
            }
        }

        index_frame_ids[index] = i;
        short absent = 0;
        /* SCALE (3) and TYPE_10 default to 128 when a component is absent. */
        if( framemap->types[i] == 3 || framemap->types[i] == 10 )
            absent = 128;

        if( (flags & 1) != 0 )
            scratch_translator_x[index] = gsmart1or2s(&data);
        else
            scratch_translator_x[index] = absent;

        if( (flags & 2) != 0 )
            scratch_translator_y[index] = gsmart1or2s(&data);
        else
            scratch_translator_y[index] = absent;

        if( (flags & 4) != 0 )
            scratch_translator_z[index] = gsmart1or2s(&data);
        else
            scratch_translator_z[index] = absent;

        int shift = frame_layout_shift(layout, framemap->types[i]);
        if( shift > 0 )
        {
            scratch_translator_x[index] >>= shift;
            scratch_translator_y[index] >>= shift;
            scratch_translator_z[index] >>= shift;
        }

        last_i = i;
        ++index;

        if( framemap->types[i] == 5 )
            def->showing = true;
    }

    if( data.position != data.size )
    {
        RSCACHE_FREE(index_frame_ids);
        RSCACHE_FREE(scratch_translator_x);
        RSCACHE_FREE(scratch_translator_y);
        RSCACHE_FREE(scratch_translator_z);
        RSCACHE_FREE(scratch_synthesized);
        RSCACHE_FREE(def->bone_flags);
        RSCACHE_FREE(def);
        return NULL;
    }

    def->translator_count = index;
    def->index_frame_ids = RSCACHE_MALLOC(index * sizeof(int));
    def->translator_arg_x = RSCACHE_MALLOC(index * sizeof(int));
    def->translator_arg_y = RSCACHE_MALLOC(index * sizeof(int));
    def->translator_arg_z = RSCACHE_MALLOC(index * sizeof(int));
    def->synthesized = RSCACHE_CALLOC((size_t)(index > 0 ? index : 1), sizeof(bool));

    for( int i = 0; i < index; ++i )
    {
        def->index_frame_ids[i] = index_frame_ids[i];
        def->translator_arg_x[i] = scratch_translator_x[i];
        def->translator_arg_y[i] = scratch_translator_y[i];
        def->translator_arg_z[i] = scratch_translator_z[i];
        def->synthesized[i] = scratch_synthesized[i];
    }

    RSCACHE_FREE(index_frame_ids);
    RSCACHE_FREE(scratch_translator_x);
    RSCACHE_FREE(scratch_translator_y);
    RSCACHE_FREE(scratch_translator_z);
    RSCACHE_FREE(scratch_synthesized);

    return def;
}

static uint32_t
frame_encode_bound(
    const struct RSCache_Dat2Frame* def,
    const struct frame_layout* layout)
{
    assert(def);
    assert(layout);

    /* Header, the flag stream, then up to three shortsmarts (2 bytes each) per
     * entry. */
    uint32_t header = 3u + (uint32_t)layout->lead_bytes;
    return header + (uint32_t)def->flag_count + (uint32_t)def->translator_count * 6u + 16u;
}

static uint32_t
frame_encode(
    const struct RSCache_Dat2Frame* def,
    const struct frame_layout* layout,
    const struct RSCache_Dat2Framemap* framemap_nullable,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(layout);
    assert(def);
    assert(out);
    if( def->flag_count > 0 && !def->bone_flags )
        return 0;
    if( def->translator_count > 0 && !def->synthesized )
        return 0;
    /* Undoing the precision shift needs bone types. */
    if( layout->shift && !framemap_nullable )
        return 0;
    if( out_capacity < frame_encode_bound(def, layout) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    for( int i = 0; i < layout->lead_bytes; i++ )
        p1(&buffer, 0);

    p2_12(&buffer, def->framemap_id);
    p1(&buffer, def->flag_count);

    /* The flag stream verbatim: the flag bits say which components were
     * present, and an absent one got a type-derived default on decode that
     * cannot be told apart from an authored value equal to it. */
    for( int i = 0; i < def->flag_count; i++ )
        p1(&buffer, def->bone_flags[i]);

    /* The value stream, in entry order, skipping the entries the decoder
     * invented: a synthesized entry always immediately precedes the real one
     * that caused it. */
    for( int i = 0; i < def->translator_count; i++ )
    {
        if( def->synthesized[i] )
            continue;

        int bone = def->index_frame_ids[i];
        if( bone < 0 || bone >= def->flag_count )
            return 0;

        int shift = 0;
        if( layout->shift )
        {
            assert(framemap_nullable->types);
            if( bone >= framemap_nullable->length )
                return 0;
            shift = frame_layout_shift(layout, framemap_nullable->types[bone]);
        }

        int flags = def->bone_flags[bone];
        if( flags & 1 )
            psmart1or2s(&buffer, def->translator_arg_x[i] * (1 << shift));
        if( flags & 2 )
            psmart1or2s(&buffer, def->translator_arg_y[i] * (1 << shift));
        if( flags & 4 )
            psmart1or2s(&buffer, def->translator_arg_z[i] * (1 << shift));
    }

    return buffer.position;
}

static int
frame_framemap_id(
    const uint8_t* bytes,
    int bytes_size,
    const struct frame_layout* layout)
{
    assert(bytes);
    assert(layout);
    struct RSCache_Buffer buffer = {
        .data = (uint8_t*)bytes, .size = (uint32_t)bytes_size, .position = 0
    };
    for( int i = 0; i < layout->lead_bytes; i++ )
        (void)g1(&buffer);
    return g2_12(&buffer);
}
