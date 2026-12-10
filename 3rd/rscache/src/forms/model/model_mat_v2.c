/*
 * model_mat_v2 -- mat_v1 plus the faceZOffsets section (OSRS 232+), which in
 * this layout follows the trailing-flag block: a gate byte, read only when a
 * byte remains in front of the trailer, and when it is 1 a signed byte per
 * face. Byte for byte the pre-forms "V3" decoder
 * (decode_version3__osrs_material), which did read the section.
 *
 * The provenance tail is captured from the end of the simple p/m/n to the
 * trailer, so it holds the section too; the pre-forms decoder then shortened
 * `tail_size` by the section's length, which is right only when nothing
 * follows the section: bytes after it would be cut from the tail's end and the
 * section's own bytes written twice. Kept as it was (no file measured has
 * such bytes); the encoder writes the shortened tail, then the section.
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
    if( gate >= 0 && prov && prov->tail_size > 0 )
    {
        int face_z_bytes = (gate == 1) ? (1 + d.model->face_count) : 1;
        if( prov->tail_size >= face_z_bytes )
            prov->tail_size -= face_z_bytes;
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
    if( model_mat_encode_body(&s, &h, model, prov) )
    {
        model_mat_encode_tail(&s, prov);
        model_enc_tail_face_z_offsets(&s, model);
        written = model_mat_encode_finish(&s, &h, out, out_capacity);
    }

    model_enc_sections_release(&s);
    return written;
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_MAT_V2 = {
    .name = "model_mat_v2",
    .format = RSCACHE_MODEL_FORMAT_V3,
    .stamp = RSCACHE_MODEL_STAMP_FFFD,
    .new_decode = model_mat_v2_decode,
    .encode = model_mat_v2_encode,
};
