#ifndef RSCACHE_REVISIONS_SLOTS_GFX_H
#define RSCACHE_REVISIONS_SLOTS_GFX_H

/*
 * Per-revision initialisers for `struct RSCache_GfxSlots`
 * (src/forms/gfx/gfx_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.gfx` member.
 *
 * OWNED BY THE GFX AREA AGENT. Data only: no `if`, `switch`, `for`, `while`
 * or `?:` (make check-forms).
 *
 * What the pre-forms derivation gave each identity (test/test_gfx_forms.c
 * pins it against that code):
 *   texture       texture_v2 from OldSchool 233, texture_v1 everywhere else;
 *   proctex       proctex_v2 from RS2 537 (rs558 onward), else proctex_v1;
 *   materials     material_v2 from RS2 629 (rs634 onward), else material_v1;
 *   procedural    RS2 dat2 from 474 (rs530 onward);
 *   sprites       sprite_pack_v2 from OldSchool 232, else sprite_pack_v1;
 *   font_metrics  font_metrics_v2 on RS2 dat2, else font_metrics_v1.
 */

#include "../../forms/gfx/gfx_slots.h"

/* dat1: none of these records is in a dat1 cache; the answers are the old
 * derivation's (a pre-474 RS2 identity). */
#define RSCACHE_GFX_SLOTS_DAT1                                                                     \
    { .texture = &RSCACHE_TEXTURE_V1, .proctex = &RSCACHE_PROCTEX_V1,                             \
      .materials = &RSCACHE_MATERIAL_V1, .procedural = false,                                     \
      .sprites = &RSCACHE_SPRITE_PACK_V1, .font_metrics = &RSCACHE_FONT_METRICS_V1 }
#define RSCACHE_GFX_SLOTS_OSRS_V1                                                                  \
    { .texture = &RSCACHE_TEXTURE_V1, .proctex = &RSCACHE_PROCTEX_V1,                             \
      .materials = &RSCACHE_MATERIAL_V1, .procedural = false,                                     \
      .sprites = &RSCACHE_SPRITE_PACK_V1, .font_metrics = &RSCACHE_FONT_METRICS_V1 }
/* OldSchool 232: the opaque-index sprite rule. */
#define RSCACHE_GFX_SLOTS_OSRS_232                                                                 \
    { .texture = &RSCACHE_TEXTURE_V1, .proctex = &RSCACHE_PROCTEX_V1,                             \
      .materials = &RSCACHE_MATERIAL_V1, .procedural = false,                                     \
      .sprites = &RSCACHE_SPRITE_PACK_V2, .font_metrics = &RSCACHE_FONT_METRICS_V1 }
/* OldSchool 233: the simplified texture record. */
#define RSCACHE_GFX_SLOTS_OSRS_233                                                                 \
    { .texture = &RSCACHE_TEXTURE_V2, .proctex = &RSCACHE_PROCTEX_V1,                             \
      .materials = &RSCACHE_MATERIAL_V1, .procedural = false,                                     \
      .sprites = &RSCACHE_SPRITE_PACK_V2, .font_metrics = &RSCACHE_FONT_METRICS_V1 }
/* RS2 530: procedural textures, no monochrome selector yet. */
#define RSCACHE_GFX_SLOTS_RS2_530                                                                  \
    { .texture = &RSCACHE_TEXTURE_V1, .proctex = &RSCACHE_PROCTEX_V1,                             \
      .materials = &RSCACHE_MATERIAL_V1, .procedural = true,                                      \
      .sprites = &RSCACHE_SPRITE_PACK_V1, .font_metrics = &RSCACHE_FONT_METRICS_V2 }
/* RS2 558: the monochrome selector (537). */
#define RSCACHE_GFX_SLOTS_RS2_558                                                                  \
    { .texture = &RSCACHE_TEXTURE_V1, .proctex = &RSCACHE_PROCTEX_V2,                             \
      .materials = &RSCACHE_MATERIAL_V1, .procedural = true,                                      \
      .sprites = &RSCACHE_SPRITE_PACK_V1, .font_metrics = &RSCACHE_FONT_METRICS_V2 }
/* RS2 634 onward: material combine mode (582) and alpha blending (629). */
#define RSCACHE_GFX_SLOTS_RS2_634                                                                  \
    { .texture = &RSCACHE_TEXTURE_V1, .proctex = &RSCACHE_PROCTEX_V2,                             \
      .materials = &RSCACHE_MATERIAL_V2, .procedural = true,                                      \
      .sprites = &RSCACHE_SPRITE_PACK_V1, .font_metrics = &RSCACHE_FONT_METRICS_V2 }

#define RSCACHE_GFX_SLOTS_LC225 RSCACHE_GFX_SLOTS_DAT1
#define RSCACHE_GFX_SLOTS_LC245_2 RSCACHE_GFX_SLOTS_DAT1
#define RSCACHE_GFX_SLOTS_LC254 RSCACHE_GFX_SLOTS_DAT1
#define RSCACHE_GFX_SLOTS_LC289 RSCACHE_GFX_SLOTS_DAT1
#define RSCACHE_GFX_SLOTS_RS377 RSCACHE_GFX_SLOTS_DAT1
#define RSCACHE_GFX_SLOTS_OSRS1 RSCACHE_GFX_SLOTS_OSRS_V1
#define RSCACHE_GFX_SLOTS_OSRS184 RSCACHE_GFX_SLOTS_OSRS_V1
#define RSCACHE_GFX_SLOTS_OSRS184_KRONOS RSCACHE_GFX_SLOTS_OSRS_V1
#define RSCACHE_GFX_SLOTS_OSRS230 RSCACHE_GFX_SLOTS_OSRS_V1
#define RSCACHE_GFX_SLOTS_OSRS222 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS223 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS224 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS225 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS226 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS227 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS228 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS229 RSCACHE_GFX_SLOTS_OSRS230
#define RSCACHE_GFX_SLOTS_OSRS231 RSCACHE_GFX_SLOTS_OSRS_V1
#define RSCACHE_GFX_SLOTS_OSRS232 RSCACHE_GFX_SLOTS_OSRS_232
#define RSCACHE_GFX_SLOTS_OSRS233 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS234 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS235 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS236 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS237 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS238 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS239 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS240 RSCACHE_GFX_SLOTS_OSRS239
#define RSCACHE_GFX_SLOTS_OSRS241 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS242 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_OSRS243 RSCACHE_GFX_SLOTS_OSRS_233
#define RSCACHE_GFX_SLOTS_RS530 RSCACHE_GFX_SLOTS_RS2_530
#define RSCACHE_GFX_SLOTS_RS558 RSCACHE_GFX_SLOTS_RS2_558
#define RSCACHE_GFX_SLOTS_RS634 RSCACHE_GFX_SLOTS_RS2_634
#define RSCACHE_GFX_SLOTS_RS634_VOID RSCACHE_GFX_SLOTS_RS2_634
#define RSCACHE_GFX_SLOTS_RS643 RSCACHE_GFX_SLOTS_RS2_634
#define RSCACHE_GFX_SLOTS_RS643_VOID RSCACHE_GFX_SLOTS_RS2_634
#define RSCACHE_GFX_SLOTS_RS727 RSCACHE_GFX_SLOTS_RS2_634

#endif
