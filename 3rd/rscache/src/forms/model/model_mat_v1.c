/*
 * model_mat_v1 -- stamp FF FD, a 26-byte trailer, section order B plus
 * animaya skins. The OSRS "material" layout before revision 232: nothing
 * after the trailing-flag block is decoded; it rides in the provenance tail.
 *
 * OWNED BY THE MODEL AREA AGENT. Body in model_mat_parts.c.
 */

#include "model_parts.h"

static struct RSCache_Model*
model_mat_v1_decode(
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov)
{
    assert(data);

    struct model_mat_decode d;
    model_mat_decode_body(&d, data, size, prov, &RSCACHE_MODEL_FORM_MAT_V1);
    return model_mat_decode_finish(&d);
}

static uint32_t
model_mat_v1_encode(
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
        model_enc_provenance_for(provenance, model, &RSCACHE_MODEL_FORM_MAT_V1, 7);

    struct model_header h;
    struct model_sections s;
    model_enc_sections_init(&s);

    uint32_t written = 0;
    if( model_mat_encode_body(&s, &h, model, prov) )
    {
        model_mat_encode_tail(&s, prov);
        written = model_mat_encode_finish(&s, &h, out, out_capacity);
    }

    model_enc_sections_release(&s);
    return written;
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_MAT_V1 = {
    .name = "model_mat_v1",
    .format = RSCACHE_MODEL_FORMAT_V3,
    .stamp = RSCACHE_MODEL_STAMP_FFFD,
    .new_decode = model_mat_v1_decode,
    .encode = model_mat_v1_encode,
};
