/*
 * model_ext_v2 -- ext_v1 plus the faceZOffsets section after the Z column
 * (OSRS 232+): a gate byte, and when it is 1 a signed byte per face.
 *
 * The section is optional by the layout's own rule: the gate is read only
 * when a byte remains in front of the trailer, so a file that ends at its Z
 * column is still an ext_v2 file, with no offsets. Whatever follows the
 * section is carried in the provenance tail. This is byte for byte the
 * pre-forms "V2" decoder (decode_version2__osrs_extended).
 *
 * OWNED BY THE MODEL AREA AGENT. Body in model_ext_parts.c.
 */

#include "model_parts.h"

static struct RSCache_Model*
model_ext_v2_decode(
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov)
{
    assert(data);

    struct model_ext_decode d;
    model_ext_decode_body(&d, data, size, prov, &RSCACHE_MODEL_FORM_EXT_V2);

    int offset = d.L.end;
    model_part_face_z_offsets_read(&d.b, d.model, &offset, size - 23);
    model_prov_tail(&d.b, prov, offset, size - 23);
    return model_ext_decode_finish(&d);
}

static uint32_t
model_ext_v2_encode(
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
        model_enc_provenance_for(provenance, model, &RSCACHE_MODEL_FORM_EXT_V2, 6);

    struct model_header h;
    struct model_sections s;
    model_enc_sections_init(&s);

    uint32_t written = 0;
    if( model_ext_encode_body(&s, &h, model, prov) )
    {
        /* The gate is always written (0 without offsets), then the tail. */
        model_enc_tail_face_z_offsets(&s, model);
        model_enc_tail_provenance(&s, prov);
        written = model_ext_encode_finish(&s, &h, out, out_capacity);
    }

    model_enc_sections_release(&s);
    return written;
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_EXT_V2 = {
    .name = "model_ext_v2",
    .format = RSCACHE_MODEL_FORMAT_V2,
    .stamp = RSCACHE_MODEL_STAMP_FFFE,
    .new_decode = model_ext_v2_decode,
    .encode = model_ext_v2_encode,
};
