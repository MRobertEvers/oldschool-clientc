/*
 * sprite_pack_v1 — a sprite pack whose stored alpha plane is used as stored
 * (every revision but OldSchool 232+; also what RSCache_Dat2SpritePackNewDecode
 * reads bytes of no stated revision with). The rev-634 decoder
 * (Class207.method1517) keeps the plane; a sprite without one gets an alpha
 * derived from its palette index.
 *
 * Byte layout and encoder: sprite_parts.c.
 */

static void
sprite_pack_v1_alpha(
    const uint8_t* pixel_idx,
    uint8_t* pixel_alpha,
    int dimension,
    bool stored)
{
    if( !stored )
        sprite_alpha_from_index(pixel_idx, pixel_alpha, dimension);
}

static struct RSCache_Dat2SpritePack*
sprite_pack_v1_new_decode(
    const uint8_t* data,
    int length)
{
    return sprite_pack_get(data, length, sprite_pack_v1_alpha);
}

const struct RSCache_SpritePackForm RSCACHE_SPRITE_PACK_V1 = {
    .name = "sprite_pack_v1",
    .new_decode = sprite_pack_v1_new_decode,
    .encode = sprite_pack_put,
    .encode_bound = sprite_pack_put_bound,
};
