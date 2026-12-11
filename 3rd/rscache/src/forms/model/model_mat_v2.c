/*
 * model_mat_v2 -- stamp FF FD, a 26-byte trailer, section order B plus
 * animaya skins; after the texture mapping columns and the trailing-flag
 * block, the faceZOffsets section: a gate byte, read only when a byte
 * remains in front of the trailer, and when it is 1 a signed byte per face.
 * The pre-forms "V3" decoder (decode_version3__osrs_material) less what it
 * got wrong:
 *
 *  - its provenance tail ran from the simple p/m/n to the trailer and was
 *    then shortened by the faceZOffsets section's length, from the END: bytes
 *    after the section were cut and the section's own bytes kept. The tail is
 *    now captured by position -- the trailing-flag block, then whatever
 *    follows the section -- and the mapping columns ride in
 *    provenance->mapping (M4);
 *  - a gate other than 0/1, or no gate, now round-trips (M2);
 *  - sections that run into the trailer reject the file.
 *
 * The one FF FD layout: there was a "mat_v1" without the section, for OSRS
 * 230/231, which no cache needs (model_sets.c, M7).
 *
 * OWNED BY THE MODEL AREA AGENT. Body in model_mat_parts.c.
 */

#include "model_parts.h"

static struct RSCache_Model*
model_mat_v2_decode(
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov)
{
    assert(data);

    struct model_mat_decode d;
    model_mat_decode_body(&d, data, size, prov, &RSCACHE_MODEL_FORM_MAT_V2);

    int offset = d.after_trailing_flag;
    int gate = model_part_face_z_offsets_read(&d.b, d.model, &offset, size - 26);
    if( prov )
    {
        prov->face_z_gate = gate;
        model_prov_tail2(&d.b, prov, d.mapping_end, d.after_trailing_flag, offset, size - 26);
    }
    return model_mat_decode_finish(&d);
}

static uint32_t
model_mat_v2_encode(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* provenance,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(model);
    assert(out);
    if( !model_enc_model_complete(model) )
        return 0;

    const struct RSCache_ModelProvenance* prov =
        model_enc_provenance_for(provenance, model, &RSCACHE_MODEL_FORM_MAT_V2, 7);

    struct model_header h;
    struct model_sections s;
    model_enc_sections_init(&s);

    uint32_t written = 0;
    if( model_mat_encode_body(&s, &h, model, prov) && model_mat_encode_tail(&s, &h, model, prov) )
        written = model_mat_encode_finish(&s, &h, out, out_capacity);

    model_enc_sections_release(&s);
    model_enc_verify(&RSCACHE_MODEL_FORM_MAT_V2, out, written);
    return written;
}

static uint32_t
model_mat_v2_cut(struct RSCache_Model* model)
{
    return model_enc_cut(&model_mat_caps, model);
}

/** The tail is the trailing-flag block, then what follows faceZOffsets: the
 *  latter is unread. */
static int
model_mat_v2_unread(const struct RSCache_ModelProvenance* prov)
{
    assert(prov);
    if( prov->tail_size <= 0 )
        return 0;
    int block = prov->tail[0] != 0 ? 11 : 1;
    return prov->tail_size > block ? prov->tail_size - block : 0;
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_MAT_V2 = {
    .name = "model_mat_v2",
    .format = RSCACHE_MODEL_FORMAT_V3,
    .stamp = RSCACHE_MODEL_STAMP_FFFD,
    .new_decode = model_mat_v2_decode,
    .encode = model_mat_v2_encode,
    .cut = model_mat_v2_cut,
    .unread = model_mat_v2_unread,
};
