/*
 * texture_v2 — OldSchool 233+'s simplified single-sprite texture record
 * (xrsps SpriteTextureLoader.decodeSimplified), a fixed seven bytes:
 *
 *   sprite id u16, average_hsl u16, opaque u8 (== 1), animation direction u8,
 *   animation speed u8
 *
 * Exact both ways. Short bytes read as zeros (the pre-forms codec, kept).
 */

static struct RSCache_Dat2Texture*
texture_v2_decode(
    struct RSCache_Dat2Texture* def,
    const uint8_t* data,
    int length)
{
    assert(def);
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)length);

    int sprite_id = g2_12(&buffer);
    def->average_hsl = g2_12(&buffer);
    def->opaque = g1(&buffer) == 1;
    def->animation_direction = g1(&buffer);
    def->animation_speed = g1(&buffer);

    def->sprite_ids_count = 1;
    def->sprite_ids = RSCACHE_MALLOC(sizeof(int));
    assert(def->sprite_ids);
    def->sprite_ids[0] = sprite_id;
    def->sprite_types = NULL;
    def->transforms = NULL;

    return def;
}

static uint32_t
texture_v2_encode(
    const struct RSCache_Dat2Texture* texture,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(texture);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    p2_12(&buffer, texture->sprite_ids_count > 0 ? texture->sprite_ids[0] : 0);
    p2_12(&buffer, texture->average_hsl);
    p1(&buffer, texture->opaque ? 1 : 0);
    p1(&buffer, texture->animation_direction);
    p1(&buffer, texture->animation_speed);
    return buffer.position;
}

const struct RSCache_TextureForm RSCACHE_TEXTURE_V2 = {
    .name = "texture_v2",
    .decode = texture_v2_decode,
    .encode = texture_v2_encode,
};
