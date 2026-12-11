/*
 * texture_v1 — the multi-sprite texture definition (every revision but
 * OldSchool 233+):
 *
 *   average_hsl u16, opaque i8 (!= 0), count u8, sprite id u16 x count,
 *   [type u8 x (count-1), an unread run u8 x (count-1)] when count > 1,
 *   transform i32 x count, animation direction u8, animation speed u8
 *
 * The client reads the unread run and ignores it; the record keeps it
 * (`sprite_unread`, G9) so a multi-sprite record re-encodes byte for byte.
 * A record shorter than its layout is rejected (F4; the pre-forms codec read
 * the missing bytes as zeros). A count of 0 leaves the arrays NULL (G4).
 */

#include "gfx_forms.h"

#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"
#include "../../datatypes/dat2_texture.h"

#include <assert.h>
#include <stdint.h>

/** Free what a failed decode allocated; `def` is left zeroed arrays. */
static void
texture_decode_fail(struct RSCache_Dat2Texture* def)
{
    RSCACHE_FREE(def->sprite_ids);
    RSCACHE_FREE(def->sprite_types);
    RSCACHE_FREE(def->transforms);
    RSCACHE_FREE(def->sprite_unread);
    def->sprite_ids = NULL;
    def->sprite_types = NULL;
    def->transforms = NULL;
    def->sprite_unread = NULL;
    def->sprite_ids_count = 0;
}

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

    if( count > 0 )
    {
        def->sprite_ids = RSCACHE_MALLOC((size_t)count * sizeof(int));
        assert(def->sprite_ids);
        def->transforms = RSCACHE_MALLOC((size_t)count * sizeof(int));
        assert(def->transforms);
    }

    for( int i = 0; i < count; i++ )
        def->sprite_ids[i] = g2_12(&buffer);

    if( count > 1 )
    {
        def->sprite_types = RSCACHE_MALLOC((size_t)(count - 1) * sizeof(int));
        assert(def->sprite_types);
        def->sprite_unread = RSCACHE_MALLOC((size_t)(count - 1) * sizeof(int));
        assert(def->sprite_unread);

        for( int i = 0; i < count - 1; i++ )
            def->sprite_types[i] = g1(&buffer);

        /* A run the reference reads and ignores: kept for the encoder (G9). */
        for( int i = 0; i < count - 1; i++ )
            def->sprite_unread[i] = g1(&buffer);
    }

    for( int i = 0; i < count; i++ )
        def->transforms[i] = g4_1234(&buffer);

    def->animation_direction = g1(&buffer);
    def->animation_speed = g1(&buffer);

    if( buffer.short_read )
    {
        texture_decode_fail(def);
        return NULL;
    }
    return def;
}

static void
texture_v1_put(
    struct RSCache_Buffer* buffer,
    const struct RSCache_Dat2Texture* texture)
{
    /* A fixed layout, not an opcode stream: every field is always written. */
    int count = texture->sprite_ids_count;

    p2_12(buffer, texture->average_hsl);
    p1(buffer, texture->opaque ? 1 : 0);
    p1(buffer, count);

    if( count > 0 )
        assert(texture->sprite_ids);
    for( int i = 0; i < count; i++ )
        p2_12(buffer, texture->sprite_ids[i]);

    if( count > 1 )
    {
        for( int i = 0; i < count - 1; i++ )
            p1(buffer, texture->sprite_types ? texture->sprite_types[i] : 0);

        /* The run the client ignores, as decoded (zeros when hand-built). */
        for( int i = 0; i < count - 1; i++ )
            p1(buffer, texture->sprite_unread ? texture->sprite_unread[i] : 0);
    }

    for( int i = 0; i < count; i++ )
        p4_1234(buffer, texture->transforms ? texture->transforms[i] : 0);

    p1(buffer, texture->animation_direction);
    p1(buffer, texture->animation_speed);
}

static uint32_t
texture_v1_encode(
    const struct RSCache_Dat2Texture* texture,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(texture);
    assert(out);
    if( texture->sprite_ids_count < 0 )
        return 0;

    /* D3: a field its byte width cannot carry refuses the record. */
    struct RSCache_Buffer buffer;
    RSCache_BufferInitProbe(&buffer);
    texture_v1_put(&buffer, texture);
    bool unfit = RSCache_BufferUnfit(&buffer);
    RSCache_BufferRelease(&buffer);
    if( unfit )
        return 0;

    RSCache_BufferInit(&buffer, out, out_capacity);
    texture_v1_put(&buffer, texture);
    return buffer.position;
}

const struct RSCache_TextureForm RSCACHE_TEXTURE_V1 = {
    .name = "texture_v1",
    .decode = texture_v1_decode,
    .encode = texture_v1_encode,
};
