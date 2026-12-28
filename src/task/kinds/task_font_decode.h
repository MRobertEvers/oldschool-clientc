#ifndef TASK_FONT_DECODE_H
#define TASK_FONT_DECODE_H

/*
 * FONT DECODE: a dat2 font as the client keeps it. Its metrics are in one
 * table and its glyphs, a sprite each, in another, under the same number.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct ToriRS_Font;

struct TaskFontDecodeIn
{
    struct TaskCacheProfile profile;
    int32_t font_id;
    int32_t reserved;
};

struct TaskParcel*
TaskFontDecode_In(
    struct RSCache const* profile,
    int font_id);

/* The font in the part, the caller's: one block (ToriRS_FontFree). */
struct ToriRS_Font*
TaskFontDecode_Open(struct TaskParcel const* part);

enum ToriRS_TaskStep
TaskFontDecode_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskFontDecode_Step(struct TaskSealed* self);

#define TASK_FONT_DECODE_KIND                                                                      \
    { .name = "font decode",                                                                       \
      .peak_bytes = 512u * 1024u,                                                                  \
      .rounds_max = 1,                                                                             \
      .begin = TaskFontDecode_Begin,                                                               \
      .step = TaskFontDecode_Step }

#endif
