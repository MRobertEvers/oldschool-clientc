/*
 * framemap_v3 — RS2 530 onward: a transform_actor byte and then a u16 mask
 * per transform, after the types.
 *
 *   [count u8][type u8 x count][actor u8 x count][mask u16 x count]
 *   [group length u8 x count][bone u8 ...][tail]
 *
 * The id is not in the payload: it is the archive/file id the caller passes.
 */

static struct RSCache_Dat2Framemap*
framemap_v3_new_decode(
    int id,
    const uint8_t* data,
    int data_size)
{
    struct RSCache_Buffer buffer = {
        .data = (uint8_t*)data, .size = (uint32_t)data_size, .position = 0
    };
    struct RSCache_Dat2Framemap* def = framemap_head_get(id, &buffer);
    framemap_actor_get(def, &buffer);
    framemap_masks_get(def, &buffer);
    framemap_groups_get(def, &buffer);
    framemap_tail_get(def, &buffer);
    return framemap_decode_end(def, &buffer);
}

static uint32_t
framemap_v3_encode_bound(const struct RSCache_Dat2Framemap* def)
{
    return framemap_bound_common(def) + (uint32_t)def->length + (uint32_t)def->length * 2u;
}

static void
framemap_v3_put(
    const struct RSCache_Dat2Framemap* def,
    struct RSCache_Buffer* buffer)
{
    framemap_head_put(def, buffer);
    framemap_actor_put(def, buffer);
    framemap_masks_put(def, buffer);
    framemap_groups_put(def, buffer);
    framemap_tail_put(def, buffer);
}

static uint32_t
framemap_v3_encode(
    const struct RSCache_Dat2Framemap* def,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(def);
    assert(out);
    if( !def->transform_actor )
        return 0;
    if( !def->masks )
        return 0;
    if( !framemap_encode_ok(def, out, out_capacity, framemap_v3_encode_bound(def)) )
        return 0;

    return framemap_put_checked(def, out, out_capacity, framemap_v3_put);
}

const struct RSCache_FramemapForm RSCACHE_FRAMEMAP_V3 = {
    .name = "framemap_v3",
    .new_decode = framemap_v3_new_decode,
    .encode = framemap_v3_encode,
    .encode_bound = framemap_v3_encode_bound,
};
