/*
 * sprite_pack_v2 — the sprite_pack_v1 bytes, read as OldSchool 232+ reads
 * them: after any stored alpha plane, every pixel whose palette index is
 * non-zero is forced fully opaque. RuneLite dropped the `else` that made the
 * plane and the derived mask exclusive, so from 232 a stored plane only ever
 * lowers the alpha of index-0 pixels.
 *
 * Byte layout and encoder: sprite_parts.c.
 */

static void
sprite_pack_v2_alpha(
    const uint8_t* pixel_idx,
    uint8_t* pixel_alpha,
    int dimension,
    bool stored)
{
    (void)stored;
    sprite_alpha_from_index(pixel_idx, pixel_alpha, dimension);
}

static struct RSCache_Dat2SpritePack*
sprite_pack_v2_new_decode(
    const uint8_t* data,
    int length)
{
    return sprite_pack_get(data, length, sprite_pack_v2_alpha);
}

const struct RSCache_SpritePackForm RSCACHE_SPRITE_PACK_V2 = {
    .name = "sprite_pack_v2",
    .new_decode = sprite_pack_v2_new_decode,
    .encode = sprite_pack_put,
    .encode_bound = sprite_pack_put_bound,
};
