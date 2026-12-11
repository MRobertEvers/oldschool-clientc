#ifndef RSCACHE_FORMS_ANIM_FORMS_H
#define RSCACHE_FORMS_ANIM_FORMS_H

/*
 * Animation canonical forms: dat2 frames and framemaps (skeletons / SeqBase).
 *
 * OWNED BY THE ANIM AREA AGENT (src/forms/README.md).
 *
 *   form          layout
 *   frame_v1      [framemap u16][count u8][flags...][smarts...]
 *                 (OldSchool; RS2 before 610)
 *   frame_v2      [unused u8][framemap u16][count u8][flags...][smarts...], and
 *                 ORIGIN/TRANSLATE components carry 2 extra bits of precision,
 *                 ROTATE 4: decode shifts them down, encode back up, which needs
 *                 the framemap's bone types (RS2 610+)
 *
 *   framemap_v1   [count][types...][group lengths...][bones...][tail]
 *                 (OldSchool; RS2 before 481)
 *   framemap_v2   ...types...[transform_actor u8...][group lengths...]...
 *                 (RS2 481..529; no revision table is in that range: the form
 *                 is what RSCache_Dat2FramemapEncode writes for a record that
 *                 carries transform_actor but no masks)
 *   framemap_v3   ...types...[transform_actor u8...][masks u16...][group lengths...]...
 *                 (RS2 530+)
 *
 * The trailing bytes after a framemap's bone groups (a skeletal base, or a
 * modern pad) are kept verbatim in every framemap form. See rs-map-viewer
 * Dat2SeqBase.load / Dat2SeqFrame.load.
 */

#include <stdint.h>

struct RSCache_Dat2Frame;
struct RSCache_Dat2Framemap;

/** One frame byte layout. */
struct RSCache_FrameForm
{
    const char* name;
    /**
     * Decode one frame against its framemap. NULL when the file names another
     * framemap, carries more flag bytes than the framemap has transforms, runs
     * short, or its transform stream is not exactly the file's remaining bytes
     * (F1: the first two asserted).
     */
    struct RSCache_Dat2Frame* (*new_decode)(
        int frame_id,
        struct RSCache_Dat2Framemap* framemap,
        const uint8_t* data,
        int data_size);
    /** Encode. `framemap_nullable` is read only by a form that needs bone
     *  types (frame_v2: 0 without one). Bytes written, 0 on failure, including
     *  a value the layout cannot carry (F2). */
    uint32_t (*encode)(
        const struct RSCache_Dat2Frame* def,
        const struct RSCache_Dat2Framemap* framemap_nullable,
        uint8_t* out,
        uint32_t out_capacity);
    /** Worst-case output size for `encode`. */
    uint32_t (*encode_bound)(const struct RSCache_Dat2Frame* def);
    /** The framemap id a frame file names; -1 for a file too short to name
     *  one. */
    int (*framemap_id)(
        const uint8_t* data,
        int data_size);
};

/** One framemap byte layout. */
struct RSCache_FramemapForm
{
    const char* name;
    /** Decode. NULL for a file cut short (F4: it read as zeros). */
    struct RSCache_Dat2Framemap* (*new_decode)(
        int id,
        const uint8_t* data,
        int data_size);
    /** Encode; the arrays this layout carries must be present. Bytes written,
     *  0 on failure, including a value a column cannot carry. */
    uint32_t (*encode)(
        const struct RSCache_Dat2Framemap* def,
        uint8_t* out,
        uint32_t out_capacity);
    /** Exact output size for `encode`. */
    uint32_t (*encode_bound)(const struct RSCache_Dat2Framemap* def);
};

extern const struct RSCache_FrameForm RSCACHE_FRAME_V1;
extern const struct RSCache_FrameForm RSCACHE_FRAME_V2;

extern const struct RSCache_FramemapForm RSCACHE_FRAMEMAP_V1;
extern const struct RSCache_FramemapForm RSCACHE_FRAMEMAP_V2;
extern const struct RSCache_FramemapForm RSCACHE_FRAMEMAP_V3;

#endif
