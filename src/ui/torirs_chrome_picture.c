#include "ui/torirs_chrome_picture.h"

#include "mem/torirs_mem.h"
#include "ui/uitree_debug_overlay.h"

#include <assert.h>
#include <string.h>

/* The smallest growth; a page is a few thousand words. */
#define PAINT_GROW_MIN 1024

/** Room for one command, its header written. @return its first argument. */
static int32_t*
paint_push(struct ToriRSChromePaint* paint, int op, int arg_count)
{
    int32_t* at;

    assert(paint);
    assert(arg_count >= 0);
    if( paint->count + 1 + arg_count > paint->capacity )
    {
        int capacity = paint->capacity ? paint->capacity * 2 : PAINT_GROW_MIN;
        int32_t* words;

        while( capacity < paint->count + 1 + arg_count )
            capacity *= 2;
        words = ToriMem_Calloc(ToriMem_Ui(), (size_t)capacity, sizeof(*words));
        if( paint->count > 0 )
            memcpy(words, paint->words, (size_t)paint->count * sizeof(*words));
        if( paint->words )
            ToriMem_Free(ToriMem_Ui(), paint->words);
        paint->words = words;
        paint->capacity = capacity;
    }
    at = paint->words + paint->count;
    at[0] = op | (arg_count << 8);
    paint->count += 1 + arg_count;
    return at + 1;
}

static void
paint_box(int32_t* args, int x, int y, int w, int h)
{
    args[0] = x;
    args[1] = y;
    args[2] = w;
    args[3] = h;
}

void
ToriRSChromePaint_Begin(struct ToriRSChromePaint* paint)
{
    assert(paint);
    paint->count = 0;
}

void
ToriRSChromePaint_Clip(struct ToriRSChromePaint* paint, int x, int y, int w, int h)
{
    paint_box(paint_push(paint, TORIRS_CHROME_OP_CLIP, TORIRS_CHROME_OP_CLIP_WORDS), x, y, w, h);
}

void
ToriRSChromePaint_Fill(
    struct ToriRSChromePaint* paint, int x, int y, int w, int h, int radius, uint32_t argb)
{
    int32_t* args = paint_push(paint, TORIRS_CHROME_OP_FILL, TORIRS_CHROME_OP_FILL_WORDS);

    paint_box(args, x, y, w, h);
    args[4] = radius;
    args[5] = (int32_t)argb;
}

void
ToriRSChromePaint_Stroke(
    struct ToriRSChromePaint* paint, int x, int y, int w, int h, int radius, int width,
    uint32_t argb)
{
    int32_t* args = paint_push(paint, TORIRS_CHROME_OP_STROKE, TORIRS_CHROME_OP_STROKE_WORDS);

    assert(width > 0);
    paint_box(args, x, y, w, h);
    args[4] = radius;
    args[5] = width;
    args[6] = (int32_t)argb;
}

void
ToriRSChromePaint_Line(
    struct ToriRSChromePaint* paint, int x0, int y0, int x1, int y1, int width, uint32_t argb)
{
    int32_t* args = paint_push(paint, TORIRS_CHROME_OP_LINE, TORIRS_CHROME_OP_LINE_WORDS);

    assert(width > 0);
    paint_box(args, x0, y0, x1, y1);
    args[4] = width;
    args[5] = (int32_t)argb;
}

void
ToriRSChromePaint_Text(
    struct ToriRSChromePaint* paint, int font_slot, int q, int x, int baseline, uint32_t argb,
    char const* text)
{
    int32_t* args;
    size_t length;
    int pen = 0;

    assert(paint);
    assert(text);
    assert(font_slot >= TORIRS_CHROME_FONT_GAME_COUNT);
    assert(font_slot < TORIRS_CHROME_FONT_SLOT_COUNT);
    length = strlen(text);
    if( length == 0 )
        return;
    args = paint_push(
        paint, TORIRS_CHROME_OP_TEXT, TORIRS_CHROME_OP_TEXT_WORDS + (int)length);
    args[0] = font_slot;
    args[1] = ToriRSChrome_FontEmPx(font_slot) * q * TORIRS_CHROME_TEXT_SIZE_ONE
              / TORIRS_CHROME_SCALE_Q_ONE;
    args[2] = x;
    args[3] = baseline;
    args[4] = (int32_t)argb;
    for( size_t i = 0; i < length; i++ )
    {
        unsigned char const c = (unsigned char)text[i];

        args[TORIRS_CHROME_OP_TEXT_WORDS + i] = (int32_t)c | (pen << 8);
        pen += ToriRSChrome_GlyphAdvanceQ(font_slot, q, c);
    }
}

void
ToriRSChromePaint_Image(
    struct ToriRSChromePaint* paint, int x, int y, int w, int h, uint32_t image, int alpha)
{
    int32_t* args = paint_push(paint, TORIRS_CHROME_OP_IMAGE, TORIRS_CHROME_OP_IMAGE_WORDS);

    assert(image != 0);
    paint_box(args, x, y, w, h);
    args[4] = (int32_t)image;
    args[5] = alpha;
}

void
ToriRSChromePaint_Free(struct ToriRSChromePaint* paint)
{
    if( !paint )
        return;
    if( paint->words )
        ToriMem_Free(ToriMem_Ui(), paint->words);
    memset(paint, 0, sizeof(*paint));
}

int
ToriRSChromePicture_Next(
    int32_t const* words, int count, int* at, int32_t const** args, int* arg_count)
{
    static int const need[TORIRS_CHROME_OP_END] = {
        [TORIRS_CHROME_OP_CLIP] = TORIRS_CHROME_OP_CLIP_WORDS,
        [TORIRS_CHROME_OP_FILL] = TORIRS_CHROME_OP_FILL_WORDS,
        [TORIRS_CHROME_OP_STROKE] = TORIRS_CHROME_OP_STROKE_WORDS,
        [TORIRS_CHROME_OP_LINE] = TORIRS_CHROME_OP_LINE_WORDS,
        [TORIRS_CHROME_OP_TEXT] = TORIRS_CHROME_OP_TEXT_WORDS,
        [TORIRS_CHROME_OP_IMAGE] = TORIRS_CHROME_OP_IMAGE_WORDS,
    };
    int op;
    int n;

    assert(at);
    assert(args);
    assert(arg_count);
    if( *at >= count )
        return 0;
    assert(words);
    op = words[*at] & 0xFF;
    n = (int)((uint32_t)words[*at] >> 8);
    assert(op != 0);
    assert(*at + 1 + n <= count);
    if( op < TORIRS_CHROME_OP_END )
        assert(n >= need[op]);
    *args = words + *at + 1;
    *arg_count = n;
    *at += 1 + n;
    return op;
}
