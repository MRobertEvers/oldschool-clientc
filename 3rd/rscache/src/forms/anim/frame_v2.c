/*
 * frame_v2 — a dat2 animation frame as RS2 610 onward stores it:
 *
 *   [unused u8][framemap id u16][flag count u8][flag bytes...][smarts...]
 *
 * As frame_v1 after the leading byte, except that the value stream carries
 * more precision than the pose uses: the client shifts ORIGIN (type 0) and
 * TRANSLATE (type 1) components right by 2 and ROTATE (type 2) by 4 when it
 * loads the frame (rs-map-viewer Dat2SeqFrame.load). Decode does the same;
 * encode shifts back, so it needs the framemap's bone types.
 */

static const uint8_t frame_v2_shift[] = { 2, 2, 4 };

static const struct frame_layout frame_v2_layout = {
    .lead_bytes = 1,
    .shift = frame_v2_shift,
    .shift_count = (int)(sizeof(frame_v2_shift) / sizeof(frame_v2_shift[0])),
};

static struct RSCache_Dat2Frame*
frame_v2_new_decode(
    int frame_id,
    struct RSCache_Dat2Framemap* framemap,
    const uint8_t* data,
    int data_size)
{
    return frame_decode(frame_id, framemap, data, data_size, &frame_v2_layout);
}

static uint32_t
frame_v2_encode(
    const struct RSCache_Dat2Frame* def,
    const struct RSCache_Dat2Framemap* framemap_nullable,
    uint8_t* out,
    uint32_t out_capacity)
{
    return frame_encode(def, &frame_v2_layout, framemap_nullable, out, out_capacity);
}

static uint32_t
frame_v2_encode_bound(const struct RSCache_Dat2Frame* def)
{
    return frame_encode_bound(def, &frame_v2_layout);
}

static int
frame_v2_framemap_id(
    const uint8_t* data,
    int data_size)
{
    return frame_framemap_id(data, data_size, &frame_v2_layout);
}

const struct RSCache_FrameForm RSCACHE_FRAME_V2 = {
    .name = "frame_v2",
    .new_decode = frame_v2_new_decode,
    .encode = frame_v2_encode,
    .encode_bound = frame_v2_encode_bound,
    .framemap_id = frame_v2_framemap_id,
};
