#ifndef RSCACHE_FORMS_MODEL_FORMS_H
#define RSCACHE_FORMS_MODEL_FORMS_H

/*
 * Model canonical forms, and the sets a revision's model slot names.
 *
 * OWNED BY THE MODEL AREA AGENT (src/forms/README.md).
 *
 * A model's layout is stamped on the file (its last two bytes), and a cache
 * mixes layouts, so a revision does not have "the" model form: it has a SET,
 * indexed by stamp, plus the form it authors new models in. Each form below is
 * one byte layout, decode and encode, built from the parts in model_parts_*.c.
 *
 *   form                  stamp   trailer  order  adds
 *   model_ob2_v1          none    18       A      the 2004 baseline
 *   model_ob3_v1          FF FF   23       B      render types, face-texture column,
 *                                                 complex mapping, version byte
 *   model_ext_v2          FF FE   23       A      animaya skins, faceZOffsets after Z
 *   model_mat_v2          FF FD   26       B      animaya skins, mapping columns
 *                                                 (carried), faceZOffsets after the
 *                                                 trailing-flag block
 *
 * ext_v2 and mat_v2 are what the pre-forms decoders called "V2" and "V3":
 * they read the faceZOffsets gate byte only when a byte remains before the
 * trailer. There were also an ext_v1 and a mat_v1 without the section, which
 * OSRS 230/231 authored in; no cache needs them, so they are gone
 * (model_sets.c says why).
 *
 * Every form's encode and decode agree: what encode writes, the same form's
 * decode reads back (checked on every encode), and a model holding something
 * the layout cannot carry -- faceZOffsets in OB2/OB3, animaya skins in
 * OB2/OB3, a complex texture triangle anywhere but OB3 (mat carries the
 * triangle, not its parameters), an OB3/mat face-info value above 1 in an
 * order-A layout, a version byte outside OB3, a texture coordinate past the
 * triangles -- is refused (0 bytes), not cut down. A value the layout reads
 * back as an equal one (a textured face's colour in an order-A layout, the
 * coordinate of an untextured face, an absent array vs an all-zero one) is
 * not refused: decode -> encode -> decode is the identity on the result.
 */

#include <stdbool.h>
#include <stdint.h>

struct RSCache_Model;
struct RSCache_ModelProvenance;

/** Which of the stamps in a file's last two bytes. NONE is "no stamp" (and
 *  every file shorter than two bytes). */
enum RSCache_ModelStamp
{
    RSCACHE_MODEL_STAMP_NONE = 0,
    RSCACHE_MODEL_STAMP_FFFF,
    RSCACHE_MODEL_STAMP_FFFE,
    RSCACHE_MODEL_STAMP_FFFD,
    RSCACHE_MODEL_STAMP_COUNT
};

/** One model byte layout. */
struct RSCache_ModelForm
{
    /** "model_ob2_v1", ... */
    const char* name;
    /** enum RSCache_ModelFormat this form records in provenance->format. The
     *  public enum names the stamp family, the form names the layout; today
     *  each stamp has one form. */
    int format;
    /** The stamp this form writes and is selected by. */
    enum RSCache_ModelStamp stamp;
    /**
     * Decode `size` bytes. `prov`, when non-NULL, is a zeroed provenance the
     * form fills (and records itself in `prov->form`). Returns NULL for bytes
     * that are not a model of this layout: every read is bounded by `size`,
     * and a read the layout's own arithmetic sends past it rejects the file.
     */
    struct RSCache_Model* (*new_decode)(
        const uint8_t* data,
        int size,
        struct RSCache_ModelProvenance* prov);
    /**
     * Encode. A provenance is used only when it was made by this form (or by
     * hand, `form == NULL`, for this form's format) for a model with the same
     * three counts; otherwise the header is derived from the model. Returns
     * bytes written, 0 on failure (see RSCache_ModelEncode).
     */
    uint32_t (*encode)(
        const struct RSCache_Model* model,
        const struct RSCache_ModelProvenance* prov,
        uint8_t* out,
        uint32_t out_capacity);
    /**
     * For a layout with nothing past its sections (OB2): do the trailer's
     * counts lay out sections that end exactly where the trailer begins?
     * NULL for a layout that ends in an open tail. What a set's `fallback`
     * is judged by.
     */
    bool (*exact)(
        const uint8_t* data,
        int size);
    /**
     * For a layout with an open tail: how many bytes a decode left that the
     * layout's structure does not account for, read from the provenance it
     * filled. What a set weighs a stamped reading by against an exact OB2
     * one. NULL for OB2.
     */
    int (*unread)(const struct RSCache_ModelProvenance* prov);
    /**
     * Drop from `model`, in place, what this layout has no section for, so
     * that encode accepts it (RSCache_ModelCutForForm). Returns
     * RSCACHE_MODEL_CUT_* bits naming what was lost.
     */
    uint32_t (*cut)(struct RSCache_Model* model);
};

/**
 * What one revision does with models.
 *
 * `by_stamp[s]` decodes a file stamped `s`. `fallback` (OB2, or NULL) is the
 * one other reading of a stamped file: an OB2 file whose face-index byte
 * count, its last two bytes, is 0xFFFD..0xFFFF. It is taken only when
 * `fallback->exact` holds -- the OB2 trailer's counts lay out sections ending
 * exactly at the trailer, which a real OB2 file always does and bytes of
 * another layout almost never do -- AND the stamped form rejects the file or
 * leaves bytes unread (`unread`); never as "whatever decodes" (model_sets.c,
 * M8).
 *
 * `author` is the layout this revision writes a model in when nothing (no
 * provenance) says otherwise.
 */
struct RSCache_ModelSet
{
    const char* name;
    const struct RSCache_ModelForm* by_stamp[RSCACHE_MODEL_STAMP_COUNT];
    const struct RSCache_ModelForm* fallback;
    const struct RSCache_ModelForm* author;
};

extern const struct RSCache_ModelForm RSCACHE_MODEL_FORM_OB2_V1;
extern const struct RSCache_ModelForm RSCACHE_MODEL_FORM_OB3_V1;
extern const struct RSCache_ModelForm RSCACHE_MODEL_FORM_EXT_V2;
extern const struct RSCache_ModelForm RSCACHE_MODEL_FORM_MAT_V2;

/* The sets the revision tables name (src/revisions/slots/slots_model.h). See
 * model_sets.c for what each holds and why. */
extern const struct RSCache_ModelSet RSCACHE_MODEL_SET_DAT1;
extern const struct RSCache_ModelSet RSCACHE_MODEL_SET_RS2_DAT2;
extern const struct RSCache_ModelSet RSCACHE_MODEL_SET_OSRS_OB2;
extern const struct RSCache_ModelSet RSCACHE_MODEL_SET_OSRS_EXT_V2;
extern const struct RSCache_ModelSet RSCACHE_MODEL_SET_RS2_DAT1_SNIFF;

/*
 * For bytes of unknown origin: a loose `.ob2` file, a plugin's shipped model,
 * a body posted to a tool -- files no revision vouches for, which a caller
 * decodes by naming this set (RSCache_ModelSetDecode). The file's trailer
 * stamp names its form (none OB2, FF FF ob3_v1, FF FE ext_v2, FF FD mat_v2),
 * and a stamped file its form rejects is OB2 if it is exactly OB2-shaped
 * (`fallback`, above). `author` is NULL:
 * the set describes reading, not a revision that writes; to encode, name the
 * format (RSCache_ModelEncodeFormat) or pass the provenance of the decode.
 *
 * A caller that has the profile of the cache the bytes came from passes it
 * instead (RSCache_ModelNewDecodeProfile): its revision's set may differ
 * (dat1 decodes every file as OB2).
 */
extern const struct RSCache_ModelSet RSCACHE_MODEL_SET_SNIFF;

/** The form for an `enum RSCache_ModelFormat` (provenance->format, the format
 *  argument of RSCache_ModelEncodeFormat): OB2 -> ob2_v1, OB3 -> ob3_v1,
 *  V2 -> ext_v2, V3 -> mat_v2 -- the forms that are byte-for-byte the
 *  pre-forms codecs. NULL for an out-of-range id. */
const struct RSCache_ModelForm*
RSCache_ModelFormForFormat(int format);

/** Decode through a set: the stamp picks the form; `fallback` reads a
 *  rejected stamped file that is exactly OB2-shaped. `out_provenance` may be
 *  NULL (no provenance). */
struct RSCache_Model*
RSCache_ModelSetDecode(
    const struct RSCache_ModelSet* set,
    const uint8_t* data,
    int data_size,
    struct RSCache_ModelProvenance** out_provenance);

#endif
