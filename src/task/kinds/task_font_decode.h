#ifndef COOP_FONT_DECODE_H
#define COOP_FONT_DECODE_H

/*
 * FONT DECODE: a dat2 font as the client keeps it. Its metrics are in one
 * table and its glyphs, a sprite each, in another, under the same number.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct ToriRS_Font;

struct CoopFontDecodeIn
{
    struct CoopProfile profile;
    int32_t font_id;
    int32_t reserved;
};

struct CoopParcel*
CoopFontDecode_In(
    struct RSCache const* profile,
    int font_id);

/* The font in the part, the caller's: one block (ToriRS_FontFree). */
struct ToriRS_Font*
CoopFontDecode_Open(struct CoopParcel const* part);

enum ToriRS_TaskStep
CoopFontDecode_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopFontDecode_Step(struct CoopSealed* self);

#define COOP_FONT_DECODE_KIND                                                                      \
    { .name = "font decode",                                                                       \
      .peak_bytes = 512u * 1024u,                                                                  \
      .rounds_max = 1,                                                                             \
      .begin = CoopFontDecode_Begin,                                                               \
      .step = CoopFontDecode_Step }

#endif
