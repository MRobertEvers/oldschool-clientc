/*
 * texture_v1 — the multi-sprite texture definition (every revision but
 * OldSchool 233+):
 *
 *   average_hsl u16, opaque i8 (!= 0), count u8, sprite id u16 x count,
 *   [type u8 x (count-1), an unread run u8 x (count-1)] when count > 1,
 *   transform i32 x count, animation direction u8, animation speed u8
 *
 * The unread run's values are lost on decode, so a multi-sprite record
 * re-encodes them as zero: the one field that keeps it from being byte-exact.
 * Short bytes read as zeros (the pre-forms codec, kept).
 */

#include "gfx_forms.h"

#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"
#include "../../datatypes/dat2_texture.h"

#include <assert.h>
#include <stdint.h>

static struct RSCache_Dat2Texture*
texture_v1_decode(
    struct RSCache_Dat2Texture* def,
    const uint8_t* data,
    int length)
{
    assert(def);
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)length);

    def->average_hsl = g2_12(&buffer);
    def->opaque = g1s(&buffer) != 0;

    int count = g1(&buffer);
    def->sprite_ids_count = count;

    def->sprite_ids = RSCACHE_MALLOC(count * sizeof(int));
    assert(def->sprite_ids);

    for( int i = 0; i < count; i++ )
        def->sprite_ids[i] = g2_12(&buffer);

    if( count > 1 )
    {
        def->sprite_types = RSCACHE_MALLOC((count - 1) * sizeof(int));
        assert(def->sprite_types);

        for( int i = 0; i < count - 1; i++ )
            def->sprite_types[i] = g1(&buffer);

        /* A run the reference reads and discards. */
        for( int i = 0; i < count - 1; i++ )
            (void)g1(&buffer);
    }

    def->transforms = RSCACHE_MALLOC(count * sizeof(int));
    assert(def->transforms);

    for( int i = 0; i < count; i++ )
        def->transforms[i] = g4_1234(&buffer);

    def->animation_direction = g1(&buffer);
    def->animation_speed = g1(&buffer);

    return def;
}

static uint32_t
texture_v1_encode(
    const struct RSCache_Dat2Texture* texture,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(texture);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    /* A fixed layout, not an opcode stream: every field is always written. */
    int count = texture->sprite_ids_count;

    p2_12(&buffer, texture->average_hsl);
    p1(&buffer, texture->opaque ? 1 : 0);
    p1(&buffer, count);

    for( int i = 0; i < count; i++ )
        p2_12(&buffer, texture->sprite_ids[i]);

    if( count > 1 )
    {
        for( int i = 0; i < count - 1; i++ )
            p1(&buffer, texture->sprite_types ? texture->sprite_types[i] : 0);

        /* The discarded run: its values are not recoverable. */
        for( int i = 0; i < count - 1; i++ )
            p1(&buffer, 0);
    }

    for( int i = 0; i < count; i++ )
        p4_1234(&buffer, texture->transforms ? texture->transforms[i] : 0);

    p1(&buffer, texture->animation_direction);
    p1(&buffer, texture->animation_speed);

    return buffer.position;
}

const struct RSCache_TextureForm RSCACHE_TEXTURE_V1 = {
    .name = "texture_v1",
    .decode = texture_v1_decode,
    .encode = texture_v1_encode,
};
