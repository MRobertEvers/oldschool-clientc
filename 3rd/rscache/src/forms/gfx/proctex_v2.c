/*
 * proctex_v2 — a procedural texture program as RS2 537 onward stores it:
 *
 *   op count u8, the operations (proctex_parts.c), colour selector u8,
 *   alpha selector u8, monochrome ("mod") selector u8, then the tail when at
 *   least 7 bytes remain.
 */

static struct RSCache_Dat2ProcTexture*
proctex_v2_new_decode(
    const uint8_t* data,
    int data_size,
    int texture_id)
{
    struct RSCache_Buffer buffer;
    bool stopped;
    struct RSCache_Dat2ProcTexture* texture =
        proctex_graph_get(data, data_size, texture_id, &buffer, &stopped);
    if( !texture || stopped )
        return proctex_refuse_short(texture, &buffer);

    proctex_selector_get(&texture->colour_op, &buffer);
    proctex_selector_get(&texture->alpha_op, &buffer);
    proctex_selector_get(&texture->monochrome_op, &buffer);
    proctex_finish(texture, &buffer);
    return proctex_refuse_short(texture, &buffer);
}

const struct RSCache_ProcTexForm RSCACHE_PROCTEX_V2 = {
    .name = "proctex_v2",
    .new_decode = proctex_v2_new_decode,
};
