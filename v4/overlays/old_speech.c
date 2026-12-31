/* What is said over the heads in 2004: words that would lie over others stand above those, and some
 * move (Client.java entityOverlays, PixFont.java). */
#include "overlays/overlays_own.h"
#include "revision/text_markup.h"
#include "toridraw_font.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum
{
    SAID_CYCLES = 150,
    SLIDE_CYCLES = 25, /* to come in, and as many to go */
    SCROLL_HALF = 50,
    SWING = 5,
    TOUCHES = 2
};

static int
measure_plain_text(
    struct ToriDraw_Font* font,
    char const* text)
{
    char escaped[TEXT_MARKUP_ESCAPED_SIZE(sizeof(((struct OldSpeech*)0)->text))];

    TextMarkup_EscapeAll(text, escaped, sizeof(escaped));
    return ToriDraw2D_MeasureString(font, escaped);
}

void
Overlays_SpeakOld(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    struct OverlayFont const* const font = &o->look->bold;
    enum OverlayEffect const effect = o->look->plain_speech ? OVERLAY_STILL : a->said_effect;
    struct OldSpeech* s;

    if( !a->said || !font->font || !a->head.is || o->speech_count == OLD_SPEECHES )
        return;
    s = &o->speeches[o->speech_count++];
    *s = (struct OldSpeech){
        .x = a->head.x,
        .y = a->head.y,
        .half_width = measure_plain_text(font->font, a->said) / 2,
        .height = font->font->line_height,
        .colour = o->look->plain_speech ? OVERLAY_YELLOW : a->said_colour,
        .effect = effect,
        .gone = SAID_CYCLES - a->said_left,
    };
    snprintf(s->text, sizeof(s->text), "%s", a->said);
    if( effect == OVERLAY_WAVES || effect == OVERLAY_WAVES_BOTH_WAYS || effect == OVERLAY_SHAKES )
    {
        s->height += 2 * SWING;
        s->y += SWING;
    }
    else if( effect == OVERLAY_SCROLLS )
        s->half_width = SCROLL_HALF + 10;
    else if( effect == OVERLAY_SLIDES )
        s->height += SWING;
}

/* Up, until it lies over none of those before it. */
static void
find_room(
    struct OldSpeech* all,
    int at)
{
    struct OldSpeech* const s = &all[at];
    bool moved = true;

    while( moved )
    {
        moved = false;
        for( int i = 0; i < at; i++ )
        {
            struct OldSpeech const* const other = &all[i];
            int const top = other->y - other->height;

            if( s->y + TOUCHES <= top || s->y - s->height >= other->y + TOUCHES ||
                s->x - s->half_width >= other->x + other->half_width ||
                s->x + s->half_width <= other->x - other->half_width || top >= s->y )
                continue;
            s->y = top;
            moved = true;
        }
    }
}

struct Clip
{
    int x;
    int y;
    int w; /* 0: none */
    int h;
};

/* `x`: its middle. In black below itself first. */
static void
put_twice(
    struct Overlays* o,
    struct OldSpeech const* s,
    int x,
    int y,
    char const* text,
    struct Clip clip)
{
    for( int under = 1; under >= 0; under-- )
    {
        struct UITreeEntityOverlay item = {
            .kind = UITREE_ENTITY_OVERLAY_TEXT,
            .x = x,
            .y = y + under,
            .font_id = o->look->bold.id,
            .color = under ? OVERLAY_BLACK : s->colour,
            .clip_x = clip.x,
            .clip_y = clip.y,
            .clip_w = clip.w,
            .clip_h = clip.h,
        };

        TextMarkup_EscapeAll(text, item.text, sizeof(item.text));
        Overlays_AddOnTop(o, &item);
    }
}

/* How far the letter is from its place. */
static void
swing(
    struct OldSpeech const* s,
    int cycle,
    int letter,
    int* right,
    int* down)
{
    double const calms = 7.0 - s->gone / 8.0;

    *right = 0;
    if( s->effect == OVERLAY_WAVES )
        *down = (int)(sin(letter / 2.0 + cycle / 5.0) * SWING);
    else if( s->effect == OVERLAY_WAVES_BOTH_WAYS )
    {
        *right = (int)(sin(letter / 5.0 + cycle / 5.0) * SWING);
        *down = (int)(sin(letter / 3.0 + cycle / 5.0) * SWING);
    }
    else
        *down = calms > 0.0 ? (int)(sin(letter / 1.5 + cycle) * calms) : 0;
}

static void
put_letters(
    struct Overlays* o,
    struct OldSpeech const* s)
{
    struct ToriDraw_Font* const font = o->look->bold.font;
    int x = s->x - measure_plain_text(font, s->text) / 2;

    for( int i = 0; s->text[i]; i++ )
    {
        char const letter[2] = { s->text[i], '\0' };
        int const width = measure_plain_text(font, letter);
        int right;
        int down;

        swing(s, o->look->cycle, i, &right, &down);
        if( letter[0] != ' ' )
            put_twice(o, s, x + width / 2 + right, s->y + down, letter, (struct Clip){ 0 });
        x += width;
    }
}

/* From the right to the left, past a window of 100 pixels. */
static void
put_scrolling(
    struct Overlays* o,
    struct OldSpeech const* s)
{
    int const width = measure_plain_text(o->look->bold.font, s->text);
    int const gone = s->gone * (width + 2 * SCROLL_HALF) / SAID_CYCLES;

    put_twice(
        o,
        s,
        s->x + SCROLL_HALF - gone + width / 2,
        s->y,
        s->text,
        (struct Clip){
            s->x - SCROLL_HALF, o->look->view_y, 2 * SCROLL_HALF, o->look->view_height });
}

/* Down into its place, and at the end down out of it. */
static void
put_sliding(
    struct Overlays* o,
    struct OldSpeech const* s)
{
    int const height = o->look->bold.font->line_height;
    int const down = s->gone < SLIDE_CYCLES                 ? s->gone - SLIDE_CYCLES
                     : s->gone > SAID_CYCLES - SLIDE_CYCLES ? s->gone - (SAID_CYCLES - SLIDE_CYCLES)
                                                            : 0;

    put_twice(
        o,
        s,
        s->x,
        s->y + down,
        s->text,
        (struct Clip){ o->look->view_x, s->y - height - 1, o->look->view_width, height + 6 });
}

void
Overlays_EndOldSpeech(struct Overlays* o)
{
    for( int i = 0; i < o->speech_count; i++ )
    {
        struct OldSpeech const* const s = &o->speeches[i];

        find_room(o->speeches, i);
        if( s->effect == OVERLAY_STILL )
            put_twice(o, s, s->x, s->y, s->text, (struct Clip){ 0 });
        else if( s->effect == OVERLAY_SCROLLS )
            put_scrolling(o, s);
        else if( s->effect == OVERLAY_SLIDES )
            put_sliding(o, s);
        else
            put_letters(o, s);
    }
    o->speech_count = 0;
}
