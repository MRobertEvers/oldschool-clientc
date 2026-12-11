/*
 * model_ext_v1 -- stamp FF FE, a 23-byte trailer, section order A plus
 * animaya skins. The OSRS "extended" layout before revision 232: nothing
 * after the Z column is decoded. Whatever a file carries there is kept,
 * verbatim, in the provenance tail and written back by the encoder.
 *
 * OWNED BY THE MODEL AREA AGENT. Body in model_ext_parts.c.
 */

#include "model_parts.h"

static struct RSCache_Model*
model_ext_v1_decode(
    const uint8_t* data,
    int size,
    struct RSCache_ModelProvenance* prov)
{
    assert(data);

    struct model_ext_decode d;
    model_ext_decode_body(&d, data, size, prov, &RSCACHE_MODEL_FORM_EXT_V1);
    model_prov_tail(&d.b, prov, d.L.end, size - 23);
    return model_ext_decode_finish(&d);
}

static uint32_t
model_ext_v1_encode(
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
        model_enc_provenance_for(provenance, model, &RSCACHE_MODEL_FORM_EXT_V1, 6);

    struct model_header h;
    struct model_sections s;
    model_enc_sections_init(&s);

    uint32_t written = 0;
    if( model_ext_encode_body(&s, &h, model, prov) )
    {
        model_enc_tail_provenance(&s, prov);
        written = model_ext_encode_finish(&s, &h, out, out_capacity);
    }

    model_enc_sections_release(&s);
    return written;
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_EXT_V1 = {
    .name = "model_ext_v1",
    .format = RSCACHE_MODEL_FORMAT_V2,
    .stamp = RSCACHE_MODEL_STAMP_FFFE,
    .new_decode = model_ext_v1_decode,
    .encode = model_ext_v1_encode,
};
