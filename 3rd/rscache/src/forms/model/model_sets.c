/*
 * Model sets: what each revision family does with a model file, by stamp.
 *
 * OWNED BY THE MODEL AREA AGENT. The revision tables name these through
 * src/revisions/slots/slots_model.h.
 *
 * ## Why the sets are what they are
 *
 * The stamp. Every OldSchool and RS2 dat2 client picks a model's layout from
 * its last two bytes -- FF FF, FF FE, FF FD, otherwise the old layout -- and
 * never looks back: there is no retry in the reference.
 *
 * The OB2 fallback (M8). The pre-forms code retried a stamped file as OB2
 * when the stamped decoder returned NULL, which it did only when an
 * allocation failed, so the retry never fired. Once the forms bound every
 * read it did fire -- on corrupt files: 7 of 3,492 corrupted inputs in
 * test_model_forms were "rescued", i.e. garbage of one layout decoded as
 * another. A retry is legitimate for exactly one file: an OB2 file whose
 * face-index byte count (its last two bytes) is 0xFFFD..0xFFFF, which only a
 * model of 11,000+ faces reaches. Such a file is recognised by arithmetic,
 * not by "it decoded": the OB2 trailer's counts lay out sections that end
 * exactly where its trailer begins (`RSCACHE_MODEL_FORM_OB2_V1.exact`;
 * 3,780 of 3,780 OB2 files in cache254.lostcity do). The set takes OB2 when
 * that holds and the stamped form either rejects the file or reads it
 * leaving bytes it cannot account for (`unread`: ext anything after
 * faceZOffsets, mat anything after the trailing block and faceZOffsets, OB3
 * more than B11's two-byte minimum after its mapping) -- a mostly-zero OB2
 * file is also a valid, permissive OB3/ext/mat reading, so "the stamped
 * form accepts it" alone would make the legitimate case unreachable
 * (test_model_fixes M8). A file both read exactly is the stamped layout's,
 * as the reference has it.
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
 * dat2, RS2 and OSRS: the stamp, with the exact-OB2 fallback.
 *
 * OSRS 230/231 (M7). These revisions used to AUTHOR "ext_v1" -- FF FE
 * without the faceZOffsets section -- while decoding FF FE as ext_v2 ("read
 * the gate if a byte is left"), so a file a 230 profile wrote with a tail
 * could be misread by its own revision. The evidence says 230 caches carry
 * the section: EXCEPTIONS.md B10 lists cache.osrs230 among the four "v2 +
 * v3" caches (with cache, cache.jan2026 and cache.osrs239), and B11 measured
 * on the v2 models of those four caches (2,676 of them) that reading the
 * region after the Z column as "gate, then face_count bytes when it is 1"
 * accounts for every file's length exactly, where ignoring it left each
 * short by face_count + 1 -- i.e. those files carry gate 1 and the block.
 * B11 does not split that count by cache; the pre-forms decoder that
 * produced it read the section for every revision. (B10's 56,306 / 56,306 byte-exact for cache.osrs230 is not evidence either
 * way: the tail carries the bytes under both readings.) So 230/231 decode
 * AND author ext_v2/mat_v2, like 232+, and no revision is left that lacks
 * the section while using FF FE / FF FD (B10: the OSRS 184 caches hold OB2
 * and OB3 only, cache.643 OB3 only). ext_v1 and mat_v1 had no user left and
 * are deleted. What only a corpus run can confirm (no OSRS cache is in this
 * tree): that every FF FE / FF FD file of a 230 and a 231 cache decodes with
 * gate 0 or 1 and an empty provenance tail after the section, i.e. that no
 * file there has bytes after its Z column (or trailing-flag block) that are
 * not this section.
 *
 * Authors: dat1 -> OB2; RS2 dat2 -> OB3; OSRS before 220 (osrs184_kronos) ->
 * OB2; OSRS 230+ -> ext_v2.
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

const struct RSCache_ModelSet RSCACHE_MODEL_SET_OSRS_EXT_V2 = {
    .name = "osrs_ext_v2",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = &RSCACHE_MODEL_FORM_EXT_V2,
};

/* rs377 (rs2 dat1, cache.rs377): what the pre-table derivation gave a 377
 * profile -- sniff every stamp with the exact-OB2 fallback, author OB2. Not
 * RSCACHE_MODEL_SET_DAT1: no census of cache.rs377 has shown that it carries
 * no stamped file, so its decode keeps the sniff until one does. */
const struct RSCache_ModelSet RSCACHE_MODEL_SET_RS2_DAT1_SNIFF = {
    .name = "rs2_dat1_sniff",
    MODEL_SET_SNIFF_ALL_STAMPS,
    .author = &RSCACHE_MODEL_FORM_OB2_V1,
};

/* Bytes of unknown origin, by a caller that names this set (model_forms.h). */
const struct RSCache_ModelSet RSCACHE_MODEL_SET_SNIFF = {
    .name = "sniff",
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

    /* The one other reading of a stamped file: exactly an OB2 file. */
    const struct RSCache_ModelForm* fallback =
        set->fallback && set->fallback != form ? set->fallback : NULL;
    bool ob2_exact = false;
    if( fallback )
    {
        assert(fallback->exact);
        ob2_exact = fallback->exact(data, data_size);
    }

    /* Judging the stamped reading needs its provenance, wanted or not. */
    struct RSCache_ModelProvenance* judge = prov;
    if( ob2_exact && !judge )
    {
        judge = (struct RSCache_ModelProvenance*)RSCACHE_CALLOC(1, sizeof(*judge));
        assert(judge);
    }
    struct RSCache_Model* model = form->new_decode(data, data_size, judge);
    if( model && ob2_exact && form->unread && form->unread(judge) > 0 )
    {
        RSCache_ModelFree(model);
        model = NULL;
    }
    if( !model && ob2_exact )
    {
        model_prov_reset(judge);
        model = fallback->new_decode(data, data_size, judge);
    }
    if( judge != prov )
        RSCache_ModelProvenanceFree(judge);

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
