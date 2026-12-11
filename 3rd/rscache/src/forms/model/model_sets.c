/*
 * Model sets: what each revision family does with a model file, by stamp.
 *
 * OWNED BY THE MODEL AREA AGENT. The revision tables name these through
 * src/revisions/slots/slots_model.h.
 *
 * ## Why the sets are what they are
 *
 * Before forms, every decode sniffed the stamp, whatever the revision, and
 * retried as OB2 when the stamped decoder returned NULL. Those decoders only
 * returned NULL when an allocation failed, so the retry never rescued
 * anything in practice. The forms bound every read and reject a file whose
 * own arithmetic leaves the buffer, which is exactly where the old decoders
 * read out of bounds; with that, the retry does what it was written for, and
 * it is kept: an unstamped file whose last two bytes happen to read FF FF /
 * FE / FD and which is not a valid stamped model is decoded as OB2.
 *
 * dat1 (lc225, lc245_2, lc254, lc289): every stamp is OB2. The 2004 client has
 * one model layout and no stamp; the stamp bytes of an OB2 file are the low
 * half of its face-index byte count, which reads FF Fx only for a model whose
 * index data is 65,533+ bytes. A census of cache254.lostcity: 3,780 models,
 * 0 end in FF FF / FE / FD, all 3,780 decode as OB2 and re-encode byte-exact.
 * Every writer of dat1 models in the tree (cache_write's dat1 port, through
 * tool_transcode_model_to_ob2) writes OB2. So there is nothing to sniff, and
 * sniffing could only misread a large OB2 file.
 *
 * dat2, RS2 and OSRS: today's sniff, with the OB2 retry. No OSRS or RS2 cache
 * is available here to census, so these keep the pre-forms behaviour exactly.
 * FF FE decodes as ext_v2 and FF FD as mat_v2 for EVERY OSRS revision, 230
 * and 231 included: the pre-forms decoder read faceZOffsets wherever a byte
 * was left, and EXCEPTIONS.md B11 measured the gate + per-face block on V2
 * models of a cache labelled osrs230, so restricting it to 232+ would change
 * decoded models that decode today. ext_v1/mat_v1 remain the forms a
 * 230/231 profile AUTHORS in; moving those revisions' decode to them is a
 * one-line change here once a real 230/231 cache shows no V2/V3 file with
 * the section.
 *
 * Authors: dat1 -> OB2; RS2 dat2 -> OB3; OSRS before 220 (osrs184_kronos) ->
 * OB2; OSRS 220..231 -> ext_v1; OSRS 232+ -> ext_v2. That is what
 * RSCache_ModelCodecVersion answered for each profile (no revision module pins
 * a model codec), with the ext version chosen by revision.
 */

#include "model_parts.h"

#include "../../datatypes/model.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

#define MODEL_SET_SNIFF_ALL_STAMPS                                                                 \
    .by_stamp = {                                                                                  \
        [RSCACHE_MODEL_STAMP_NONE] = &RSCACHE_MODEL_FORM_OB2_V1,                                   \
        [RSCACHE_MODEL_STAMP_FFFF] = &RSCACHE_MODEL_FORM_OB3_V1,                                   \
        [RSCACHE_MODEL_STAMP_FFFE] = &RSCACHE_MODEL_FORM_EXT_V2,                                   \
        [RSCACHE_MODEL_STAMP_FFFD] = &RSCACHE_MODEL_FORM_MAT_V2,                                   \
    },                                                                                             \
    .fallback = &RSCACHE_MODEL_FORM_OB2_V1

const struct RSCache_ModelSet RSCACHE_MODEL_SET_DAT1 = {
    .name = "dat1",
    .by_stamp = {
        [RSCACHE_MODEL_STAMP_NONE] = &RSCACHE_MODEL_FORM_OB2_V1,
        [RSCACHE_MODEL_STAMP_FFFF] = &RSCACHE_MODEL_FORM_OB2_V1,
        [RSCACHE_MODEL_STAMP_FFFE] = &RSCACHE_MODEL_FORM_OB2_V1,
        [RSCACHE_MODEL_STAMP_FFFD] = &RSCACHE_MODEL_FORM_OB2_V1,
    },
    .fallback = NULL,
    .author = &RSCACHE_MODEL_FORM_OB2_V1,
};

const struct RSCache_ModelSet RSCACHE_MODEL_SET_RS2_DAT2 = {
    .name = "rs2_dat2",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = &RSCACHE_MODEL_FORM_OB3_V1,
};

const struct RSCache_ModelSet RSCACHE_MODEL_SET_OSRS_OB2 = {
    .name = "osrs_ob2",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = &RSCACHE_MODEL_FORM_OB2_V1,
};

const struct RSCache_ModelSet RSCACHE_MODEL_SET_OSRS_EXT_V1 = {
    .name = "osrs_ext_v1",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = &RSCACHE_MODEL_FORM_EXT_V1,
};

const struct RSCache_ModelSet RSCACHE_MODEL_SET_OSRS_EXT_V2 = {
    .name = "osrs_ext_v2",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = &RSCACHE_MODEL_FORM_EXT_V2,
};

/* rs377 (rs2 dat1, cache.rs377): what the pre-table derivation gave a 377
 * profile -- sniff every stamp with the OB2 retry, author OB2. Not
 * RSCACHE_MODEL_SET_DAT1: no census of cache.rs377 has shown that it carries
 * no stamped file, so its decode keeps the sniff until one does. */
const struct RSCache_ModelSet RSCACHE_MODEL_SET_RS2_DAT1_SNIFF = {
    .name = "rs2_dat1_sniff",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = &RSCACHE_MODEL_FORM_OB2_V1,
};

/* LEGACY BRIDGE -- see model_forms.h. Delete with the NULL-rev tolerance. */
const struct RSCache_ModelSet RSCACHE_MODEL_SET_LEGACY_SNIFF_ALL = {
    .name = "legacy_sniff_all",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = NULL,
};

/* Indexed by enum RSCache_ModelFormat. */
static const struct RSCache_ModelForm* const model_forms_by_format[] = {
    [RSCACHE_MODEL_FORMAT_OB2] = &RSCACHE_MODEL_FORM_OB2_V1,
    [RSCACHE_MODEL_FORMAT_OB3] = &RSCACHE_MODEL_FORM_OB3_V1,
    [RSCACHE_MODEL_FORMAT_V2] = &RSCACHE_MODEL_FORM_EXT_V2,
    [RSCACHE_MODEL_FORMAT_V3] = &RSCACHE_MODEL_FORM_MAT_V2,
};

const struct RSCache_ModelForm*
RSCache_ModelFormForFormat(int format)
{
    int count = (int)(sizeof(model_forms_by_format) / sizeof(model_forms_by_format[0]));
    if( format < 0 || format >= count )
        return NULL;
    return model_forms_by_format[format];
}

/* Indexed by the last byte of an FF-prefixed file. */
static enum RSCache_ModelStamp
model_stamp_of(
    const uint8_t* data,
    int size)
{
    static const enum RSCache_ModelStamp by_last_byte[3] = {
        RSCACHE_MODEL_STAMP_FFFD, /* 0xFD */
        RSCACHE_MODEL_STAMP_FFFE, /* 0xFE */
        RSCACHE_MODEL_STAMP_FFFF, /* 0xFF */
    };

    if( size < 2 || data[size - 2] != 0xFF || data[size - 1] < 0xFD )
        return RSCACHE_MODEL_STAMP_NONE;
    return by_last_byte[data[size - 1] - 0xFD];
}

struct RSCache_Model*
RSCache_ModelSetDecode(
    const struct RSCache_ModelSet* set,
    const uint8_t* data,
    int data_size,
    struct RSCache_ModelProvenance** out_provenance)
{
    assert(set);

    struct RSCache_ModelProvenance* prov = NULL;
    if( out_provenance )
    {
        *out_provenance = NULL;
        prov = (struct RSCache_ModelProvenance*)RSCACHE_CALLOC(1, sizeof(*prov));
        assert(prov);
    }

    const struct RSCache_ModelForm* form = set->by_stamp[model_stamp_of(data, data_size)];
    assert(form);
    struct RSCache_Model* model = form->new_decode(data, data_size, prov);

    if( !model && set->fallback && set->fallback != form )
    {
        model_prov_reset(prov);
        model = set->fallback->new_decode(data, data_size, prov);
    }

    if( !model )
    {
        RSCache_ModelProvenanceFree(prov);
        return NULL;
    }

    /* A model with face bone weights but no alphas gets an all-zero (opaque)
     * alpha array, so an animation has somewhere to write transparency. Not a
     * layout property: every form's result gets it. */
    if( model->face_bone_map && !model->face_alphas )
    {
        model->face_alphas = (uint8_t*)RSCACHE_MALLOC((size_t)model->face_count * sizeof(uint8_t));
        assert(model->face_alphas || model->face_count == 0);
        if( model->face_count > 0 )
            memset(model->face_alphas, 0, (size_t)model->face_count * sizeof(uint8_t));
    }

    if( out_provenance )
        *out_provenance = prov;
    return model;
}
