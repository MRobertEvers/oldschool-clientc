/*
 * frame_v1 — a dat2 animation frame as OldSchool and RS2 before 610 store it:
 *
 *   [framemap id u16][flag count u8][one flag byte per bone...][smarts...]
 *
 * Bit 0/1/2 of a bone's flag byte says its x/y/z component is in the value
 * stream (a signed 1-or-2-byte smart); an absent component is 128 for SCALE
 * (type 3) and type 10 bones, 0 otherwise. Values are used as stored.
 */

static const struct frame_layout frame_v1_layout = { .lead_bytes = 0, .shift = NULL, .shift_count = 0 };

static struct RSCache_Dat2Frame*
frame_v1_new_decode(
    int frame_id,
    struct RSCache_Dat2Framemap* framemap,
    const uint8_t* data,
    int data_size)
{
    return frame_decode(frame_id, framemap, data, data_size, &frame_v1_layout);
}

static uint32_t
frame_v1_encode(
    const struct RSCache_Dat2Frame* def,
    const struct RSCache_Dat2Framemap* framemap_nullable,
    uint8_t* out,
    uint32_t out_capacity)
{
    return frame_encode(def, &frame_v1_layout, framemap_nullable, out, out_capacity);
}

static uint32_t
frame_v1_encode_bound(const struct RSCache_Dat2Frame* def)
{
    return frame_encode_bound(def, &frame_v1_layout);
}

static int
frame_v1_framemap_id(
    const uint8_t* data,
    int data_size)
{
    return frame_framemap_id(data, data_size, &frame_v1_layout);
}

const struct RSCache_FrameForm RSCACHE_FRAME_V1 = {
    .name = "frame_v1",
    .new_decode = frame_v1_new_decode,
    .encode = frame_v1_encode,
    .encode_bound = frame_v1_encode_bound,
    .framemap_id = frame_v1_framemap_id,
};
