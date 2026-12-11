/*
 * model_ext_v2 -- stamp FF FE, a 23-byte trailer, section order A plus
 * animaya skins, then the faceZOffsets section after the Z column: a gate
 * byte, and when it is 1 a signed byte per face.
 *
 * The section is optional by the layout's own rule: the gate is read only
 * when a byte remains in front of the trailer, so a file that ends at its Z
 * column is still an ext_v2 file, with no offsets. The gate's exact value
 * (or its absence) is kept in provenance->face_z_gate, whatever follows the
 * section in the provenance tail. The pre-forms "V2" decoder
 * (decode_version2__osrs_extended) less two things it got wrong: a gate
 * other than 0/1, or a missing gate, now round-trips byte-exact (M2), and
 * sections that run into the trailer reject the file.
 *
 * The one FF FE layout: there was an "ext_v1" without the section, for OSRS
 * 230/231, which no cache needs (model_sets.c, M7).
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
    int gate = model_part_face_z_offsets_read(&d.b, d.model, &offset, size - 23);
    if( prov )
        prov->face_z_gate = gate;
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
        /* The gate as recorded (0 without a provenance), then what followed
         * the section. */
        int gate = model_enc_face_z(&s, model, prov);
        if( gate >= 0 &&
            model_enc_tail_post(&s, prov ? prov->tail : NULL, prov ? prov->tail_size : 0, gate == 1) )
            written = model_ext_encode_finish(&s, &h, out, out_capacity);
    }

    model_enc_sections_release(&s);
    model_enc_verify(&RSCACHE_MODEL_FORM_EXT_V2, out, written);
    return written;
}

static uint32_t
model_ext_v2_cut(struct RSCache_Model* model)
{
    return model_enc_cut(&model_ext_caps, model);
}

/** The tail is what follows faceZOffsets: all of it is unread. */
static int
model_ext_v2_unread(const struct RSCache_ModelProvenance* prov)
{
    assert(prov);
    return prov->tail_size;
}

const struct RSCache_ModelForm RSCACHE_MODEL_FORM_EXT_V2 = {
    .name = "model_ext_v2",
    .format = RSCACHE_MODEL_FORMAT_V2,
    .stamp = RSCACHE_MODEL_STAMP_FFFE,
    .new_decode = model_ext_v2_decode,
    .encode = model_ext_v2_encode,
    .cut = model_ext_v2_cut,
    .unread = model_ext_v2_unread,
};
