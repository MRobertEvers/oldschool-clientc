#ifndef SRC_UI_TORIRS_CHROME_PICTURE_H
#define SRC_UI_TORIRS_CHROME_PICTURE_H

/*
 * Builds one picture of the chrome protocol (torirs_chrome_protocol.h), and
 * walks one. The words grow in the UI group and are kept between pictures.
 *
 * Text is measured here, in the face the model lays out with, so that every
 * platform puts each glyph on the same pixel.
 */

#include "ui/torirs_chrome_protocol.h"

struct ToriRSChromePaint
{
    int32_t* words;
    int count;
    int capacity;
};

/** Start an empty picture. The words of the last one are kept to reuse. */
void
ToriRSChromePaint_Begin(struct ToriRSChromePaint* paint);

void
ToriRSChromePaint_Clip(struct ToriRSChromePaint* paint, int x, int y, int w, int h);

void
ToriRSChromePaint_Fill(
    struct ToriRSChromePaint* paint, int x, int y, int w, int h, int radius, uint32_t argb);

void
ToriRSChromePaint_Stroke(
    struct ToriRSChromePaint* paint, int x, int y, int w, int h, int radius, int width,
    uint32_t argb);

void
ToriRSChromePaint_Line(
    struct ToriRSChromePaint* paint, int x0, int y0, int x1, int y1, int width, uint32_t argb);

/** `font_slot` is an enum ToriRSChromeFontSlot of a UI face; `q` the chrome
 *  scale in quarters. An empty text adds nothing. */
void
ToriRSChromePaint_Text(
    struct ToriRSChromePaint* paint, int font_slot, int q, int x, int baseline, uint32_t argb,
    char const* text);

void
ToriRSChromePaint_Image(
    struct ToriRSChromePaint* paint, int x, int y, int w, int h, uint32_t image, int alpha);

/** Gives the words back. Accepts one never begun. */
void
ToriRSChromePaint_Free(struct ToriRSChromePaint* paint);

/**
 * Step through a picture. `*at` starts at 0.
 * @return the op, its words in `*args` and their number in `*arg_count`; or 0
 * at the end. Asserts that no command runs past the end or is too short.
 */
int
ToriRSChromePicture_Next(
    int32_t const* words, int count, int* at, int32_t const** args, int* arg_count);

#endif
