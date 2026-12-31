#ifndef RSCACHE_FORMS_GFX_SLOTS_H
#define RSCACHE_FORMS_GFX_SLOTS_H

/*
 * The gfx area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * graphics datatype, the canonical form a revision calls.
 *
 * Covers: dat2 textures (sprite-backed and procedural), the materials table,
 * sprite packs and font metrics (gfx_forms.h).
 *
 * Not here, because no revision lays them out differently and no entry point
 * takes a profile: the dat1 pix8 / pix32 sprites and pix fonts
 * (dat1_pix8.c, dat1_pix32.c, dat1_pix_font.c).
 *
 * OWNED BY THE GFX AREA AGENT. Only that agent edits this file, its
 * src/forms/gfx/ directory and src/revisions/slots/slots_gfx.h. See
 * src/forms/README.md.
 *
 * Every revision states every member (src/revisions/slots/slots_gfx.h), even
 * one whose cache holds no such record: that is the form the pre-forms
 * derivation gave it. A profile without a revision table is refused
 * (RSCache_ProfileRev asserts).
 */

#include "gfx_forms.h"

#include <stdbool.h>

struct RSCache_GfxSlots
{
    /** Sprite-backed texture records (table 9): texture_v1, texture_v2. */
    const struct RSCache_TextureForm* texture;
    /** Procedural texture programs (table 9 on RS2 474+): proctex_v1, v2. */
    const struct RSCache_ProcTexForm* proctex;
    /** The materials table (table 26): material_v1, material_v2. */
    const struct RSCache_MaterialForm* materials;
    /** Whether this revision's textures are procedural programs rather than
     *  sprite-backed records, given a materials table
     *  (RSCache_Dat2UsesProcTextures). Data, not a layout: no form reads it. */
    bool procedural;
    /** Sprite packs (table 8) read through RSCache_Dat2SpritePackNewDecodeProfile:
     *  sprite_pack_v1, sprite_pack_v2. */
    const struct RSCache_SpritePackForm* sprites;
    /** Font metrics (table 13): font_metrics_v1, font_metrics_v2. */
    const struct RSCache_FontMetricsForm* font_metrics;
};

#endif
