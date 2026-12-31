#ifndef RSCACHE_TOOLS_TRANSCODE_H
#define RSCACHE_TOOLS_TRANSCODE_H

#include "rscache.h"

#include <stdint.h>

/**
 * Convert a dat1 AnimBase into a dat2 Framemap (V1 layout).
 * Caller frees with RSCache_Dat2FramemapFree.
 */
struct RSCache_Dat2Framemap*
tool_transcode_animbase_to_framemap(
    const struct RSCache_Dat1AnimBase* base,
    int framemap_id);

/**
 * Convert a dat2 Framemap into a dat1 AnimBase.
 * Drops transform_actor / masks / tail with a warning line when present.
 * Caller frees via the AnimBaseFrames free path (or free fields manually).
 */
struct RSCache_Dat1AnimBase*
tool_transcode_framemap_to_animbase(
    const struct RSCache_Dat2Framemap* fm,
    char*** warnings,
    int* warning_count);

/**
 * Encode `model` in `form` for a cache that writes it: the provenance is used
 * only if `form` made it (bytes come back as they were); otherwise the model
 * is first cut down to what `form` carries (RSCache_ModelCutForForm), with one
 * warning naming what was dropped, and the header derived. NULL, with a
 * warning naming `what`, when `form` still refuses the model. Caller frees.
 */
uint8_t*
tool_transcode_model_to_form(
    const struct RSCache_ModelForm* form,
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov,
    const char* what,
    uint32_t* out_size,
    char*** warnings,
    int* warning_count);

/** tool_transcode_model_to_form in OB2, for dat1 destinations. */
uint8_t*
tool_transcode_model_to_ob2(
    const struct RSCache_Model* model,
    const struct RSCache_ModelProvenance* prov,
    uint32_t* out_size,
    char*** warnings,
    int* warning_count);

/**
 * Field-for-field copy of a decoded dat2 frame into a dat1 AnimFrame.
 * Copies provenance (flag_count / bone_flags / synthesized) so
 * RSCache_Dat1AnimBaseFramesEncode can reproduce the flag stream.
 * Narrows translator args to int16_t (warns on clamp). `base` is shared and
 * not owned by `out`. Returns 1 on success, 0 on allocation failure.
 */
int
tool_transcode_dat2_frame_to_dat1(
    const struct RSCache_Dat2Frame* src,
    struct RSCache_Dat1AnimBase* base,
    int dst_frame_id,
    int delay,
    struct RSCache_Dat1AnimFrame* out,
    char*** warnings,
    int* warning_count);

#endif
