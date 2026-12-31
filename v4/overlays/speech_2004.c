/* What is said over the heads in 2004: words that would lie over others stand above those, and some
 * move (Client.java entityOverlays, PixFont.java). */
#include "overlays/overlays_internal.h"
#include "revision/text_markup.h"
#include "toridraw_font.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum
{
    SPEECH_CYCLES = 150,
    SLIDE_CYCLES = 25, /* to come in, and as many to go */
    SCROLL_HALF = 50,
    SWING_PIXELS = 5,
    MIN_OVERLAP = 2
};

static int
measure_plain_text(
    struct ToriDraw_Font* font,
    char const* text)
{
    char escaped[TEXT_MARKUP_ESCAPED_SIZE(sizeof(((struct Speech2004*)0)->text))];

    TextMarkup_EscapeAll(text, escaped, sizeof(escaped));
    return ToriDraw2D_MeasureString(font, escaped);
}

void
Overlays_AddSpeech2004(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    struct OverlayFont const* const font = &o->settings->bold;
    enum OverlayEffect const effect =
        o->settings->plain_speech ? OVERLAY_EFFECT_NONE : a->speech_effect;
    struct Speech2004* s;

    if( !a->speech || !font->font || !a->head.is_visible ||
        o->speech_2004_count == MAX_SPEECH_2004 )
        return;
    s = &o->speech_2004[o->speech_2004_count++];
    *s = (struct Speech2004){
        .x = a->head.x,
        .y = a->head.y,
        .half_width = measure_plain_text(font->font, a->speech) / 2,
        .height = font->font->line_height,
        .colour = o->settings->plain_speech ? OVERLAY_YELLOW : a->speech_colour,
        .effect = effect,
        .cycles_shown = SPEECH_CYCLES - a->speech_cycles_left,
    };
    snprintf(s->text, sizeof(s->text), "%s", a->speech);
    if( effect == OVERLAY_EFFECT_WAVE || effect == OVERLAY_EFFECT_WAVE2 ||
        effect == OVERLAY_EFFECT_SHAKE )
    {
        s->height += 2 * SWING_PIXELS;
        s->y += SWING_PIXELS;
    }
    else if( effect == OVERLAY_EFFECT_SCROLL )
        s->half_width = SCROLL_HALF + 10;
    else if( effect == OVERLAY_EFFECT_SLIDE )
        s->height += SWING_PIXELS;
}

/* Up, until it lies over none of those before it. */
static void
move_above_others(
    struct Speech2004* all,
    int at)
{
    struct Speech2004* const s = &all[at];
    bool moved = true;

    while( moved )
    {
        moved = false;
        for( int i = 0; i < at; i++ )
        {
            struct Speech2004 const* const other = &all[i];
            int const top = other->y - other->height;

            if( s->y + MIN_OVERLAP <= top || s->y - s->height >= other->y + MIN_OVERLAP ||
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
add_shadowed_text(
    struct Overlays* o,
    struct Speech2004 const* s,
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
            .font_id = o->settings->bold.id,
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
get_letter_offset(
    struct Speech2004 const* s,
    int cycle,
    int letter,
    int* right,
    int* down)
{
    double const calms = 7.0 - s->cycles_shown / 8.0;

    *right = 0;
    if( s->effect == OVERLAY_EFFECT_WAVE )
        *down = (int)(sin(letter / 2.0 + cycle / 5.0) * SWING_PIXELS);
    else if( s->effect == OVERLAY_EFFECT_WAVE2 )
    {
        *right = (int)(sin(letter / 5.0 + cycle / 5.0) * SWING_PIXELS);
        *down = (int)(sin(letter / 3.0 + cycle / 5.0) * SWING_PIXELS);
    }
    else
        *down = calms > 0.0 ? (int)(sin(letter / 1.5 + cycle) * calms) : 0;
}

static void
add_moving_letters(
    struct Overlays* o,
    struct Speech2004 const* s)
{
    struct ToriDraw_Font* const font = o->settings->bold.font;
    int x = s->x - measure_plain_text(font, s->text) / 2;

    for( int i = 0; s->text[i]; i++ )
    {
        char const letter[2] = { s->text[i], '\0' };
        int const width = measure_plain_text(font, letter);
        int right;
        int down;

        get_letter_offset(s, o->settings->cycle, i, &right, &down);
        if( letter[0] != ' ' )
            add_shadowed_text(o, s, x + width / 2 + right, s->y + down, letter, (struct Clip){ 0 });
        x += width;
    }
}

/* From the right to the left, past a window of 100 pixels. */
static void
add_scrolling_text(
    struct Overlays* o,
    struct Speech2004 const* s)
{
    int const width = measure_plain_text(o->settings->bold.font, s->text);
    int const gone = s->cycles_shown * (width + 2 * SCROLL_HALF) / SPEECH_CYCLES;

    add_shadowed_text(
        o,
        s,
        s->x + SCROLL_HALF - gone + width / 2,
        s->y,
        s->text,
        (struct Clip){
            s->x - SCROLL_HALF, o->settings->view_y, 2 * SCROLL_HALF, o->settings->view_height });
}

/* Down into its place, and at the end down out of it. */
static void
add_sliding_text(
    struct Overlays* o,
    struct Speech2004 const* s)
{
    int const height = o->settings->bold.font->line_height;
    int const down = s->cycles_shown < SLIDE_CYCLES ? s->cycles_shown - SLIDE_CYCLES
                     : s->cycles_shown > SPEECH_CYCLES - SLIDE_CYCLES
                         ? s->cycles_shown - (SPEECH_CYCLES - SLIDE_CYCLES)
                         : 0;

    add_shadowed_text(
        o,
        s,
        s->x,
        s->y + down,
        s->text,
        (struct Clip){
            o->settings->view_x, s->y - height - 1, o->settings->view_width, height + 6 });
}

void
Overlays_PlaceSpeech2004(struct Overlays* o)
{
    for( int i = 0; i < o->speech_2004_count; i++ )
    {
        struct Speech2004 const* const s = &o->speech_2004[i];

        move_above_others(o->speech_2004, i);
        if( s->effect == OVERLAY_EFFECT_NONE )
            add_shadowed_text(o, s, s->x, s->y, s->text, (struct Clip){ 0 });
        else if( s->effect == OVERLAY_EFFECT_SCROLL )
            add_scrolling_text(o, s);
        else if( s->effect == OVERLAY_EFFECT_SLIDE )
            add_sliding_text(o, s);
        else
            add_moving_letters(o, s);
    }
    o->speech_2004_count = 0;
}
