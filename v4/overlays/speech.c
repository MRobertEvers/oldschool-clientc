/* What is said over the heads: some of it moves, and some has a colour for each letter (2004:
 * Client.java entityOverlays, PixFont.java; today: game/rs_overhead_speech.h). In 2004 lines that
 * would lie over others stand above those. */
#include "game/rs_overhead_speech.h"
#include "overlays/overlays_internal.h"
#include "text/text_markup.h"
#include "toridraw_font.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    SWING_PIXELS = 5,
    MIN_OVERLAP = 2
};

static struct SpeechLine*
add_line(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    bool const plain = o->settings->plain_speech;
    struct SpeechLine* line;

    if( !a->speech || !o->settings->bold.font || !a->head.is_visible ||
        o->speech_line_count == MAX_SPEECH_LINES )
        return NULL;
    line = &o->speech_lines[o->speech_line_count++];
    *line = (struct SpeechLine){
        .x = a->head.x,
        .y = a->head.y,
        .colour = plain ? OVERLAY_YELLOW : a->speech_colour,
        .effect = plain ? OVERLAY_EFFECT_NONE : a->speech_effect,
        .cycles_shown = RS_SPEECH_CYCLES - a->speech_cycles_left,
    };
    if( !plain )
        line->letter_colours = a->speech_letter_colours;
    return line;
}

void
Overlays_AddSpeech(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    struct SpeechLine* const line = add_line(o, a);

    if( line )
        snprintf(line->text, sizeof(line->text), "%s", a->speech);
}

void
Overlays_AddSpeech2004(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    struct SpeechLine* const line = add_line(o, a);
    struct ToriDraw_Font* const font = o->settings->bold.font;

    if( !line )
        return;
    TextMarkup_EscapeAll(a->speech, line->text, sizeof(line->text));
    line->avoids_others = true;
    line->half_width = ToriDraw2D_MeasureString(font, line->text) / 2;
    line->height = font->line_height;
    if( line->effect == OVERLAY_EFFECT_WAVE || line->effect == OVERLAY_EFFECT_WAVE2 ||
        line->effect == OVERLAY_EFFECT_SHAKE )
    {
        line->height += 2 * SWING_PIXELS;
        line->y += SWING_PIXELS;
    }
    else if( line->effect == OVERLAY_EFFECT_SCROLL )
        line->half_width = RS_SPEECH_SCROLL_HALF_WIDTH + 10;
    else if( line->effect == OVERLAY_EFFECT_SLIDE )
        line->height += SWING_PIXELS;
}

/* Up, until it lies over none of those before it. */
static void
move_above_others(
    struct SpeechLine* all,
    int at)
{
    struct SpeechLine* const s = &all[at];
    bool moved = true;

    while( moved )
    {
        moved = false;
        for( int i = 0; i < at; i++ )
        {
            struct SpeechLine const* const other = &all[i];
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
    int x,
    int y,
    char const* text,
    uint32_t colour,
    struct Clip clip)
{
    for( int under = 1; under >= 0; under-- )
    {
        struct UITreeEntityOverlay item = {
            .kind = UITREE_ENTITY_OVERLAY_TEXT,
            .x = x,
            .y = y + under,
            .font_id = o->settings->bold.id,
            .color = under ? OVERLAY_BLACK : colour,
            .clip_x = clip.x,
            .clip_y = clip.y,
            .clip_w = clip.w,
            .clip_h = clip.h,
        };

        snprintf(item.text, sizeof(item.text), "%s", text);
        Overlays_AddOnTop(o, &item);
    }
}

static enum RS_SpeechEffect
get_letter_effect(enum OverlayEffect effect)
{
    return effect == OVERLAY_EFFECT_WAVE    ? RS_SPEECH_EFFECT_WAVE
           : effect == OVERLAY_EFFECT_WAVE2 ? RS_SPEECH_EFFECT_WAVE2
           : effect == OVERLAY_EFFECT_SHAKE ? RS_SPEECH_EFFECT_SHAKE
                                            : RS_SPEECH_EFFECT_NONE;
}

/* The line letter by letter: each is moved, or has its colour, by itself. `x`: its middle. */
static void
add_letters(
    struct Overlays* o,
    struct SpeechLine const* s,
    int x,
    int y,
    struct Clip clip)
{
    struct ToriDraw_Font* const font = o->settings->bold.font;
    struct SpeechColours const* const colours = &s->letter_colours;
    bool const is_coloured =
        RS_OverheadSpeech_HasLetterColours(colours->colour, colours->pattern_length);
    int const letters = (int)strlen(s->text);
    char letter[8];
    int number = 0;
    int size;

    x -= ToriDraw2D_MeasureString(font, s->text) / 2;
    for( int at = 0; (size = RS_OverheadSpeech_CopyLetter(s->text, at, letter)) > 0; at += size )
    {
        int const width = ToriDraw2D_MeasureString(font, letter);
        uint32_t const colour =
            is_coloured
                ? RS_OverheadSpeech_LetterColourArgb(
                      colours->colour, colours->pattern, colours->pattern_length, number, letters)
                : s->colour;
        int right;
        int down;

        RS_OverheadSpeech_LetterOffset(
            get_letter_effect(s->effect),
            number,
            o->settings->cycle,
            s->cycles_shown,
            &right,
            &down);
        if( letter[0] != ' ' )
            add_shadowed_text(o, x + width / 2 + right, y + down, letter, colour, clip);
        x += width;
        number++;
    }
}

/* The whole line there. */
static void
add_line_text(
    struct Overlays* o,
    struct SpeechLine const* s,
    int x,
    int y,
    struct Clip clip)
{
    if( get_letter_effect(s->effect) != RS_SPEECH_EFFECT_NONE ||
        RS_OverheadSpeech_HasLetterColours(
            s->letter_colours.colour, s->letter_colours.pattern_length) )
        add_letters(o, s, x, y, clip);
    else
        add_shadowed_text(o, x, y, s->text, s->colour, clip);
}

/* From the right to the left, past a window of 100 pixels. */
static void
add_scrolling_text(
    struct Overlays* o,
    struct SpeechLine const* s)
{
    int const width = ToriDraw2D_MeasureString(o->settings->bold.font, s->text);

    add_line_text(
        o,
        s,
        s->x + RS_SPEECH_SCROLL_HALF_WIDTH + width / 2 -
            RS_OverheadSpeech_ScrollOffset(width, s->cycles_shown),
        s->y,
        (struct Clip){ s->x - RS_SPEECH_SCROLL_HALF_WIDTH,
                       o->settings->view_y,
                       2 * RS_SPEECH_SCROLL_HALF_WIDTH,
                       o->settings->view_height });
}

/* Down into its place, and at the end down out of it. */
static void
add_sliding_text(
    struct Overlays* o,
    struct SpeechLine const* s)
{
    int const height = o->settings->bold.font->line_height;

    add_line_text(
        o,
        s,
        s->x,
        s->y + RS_OverheadSpeech_SlideOffset(s->cycles_shown),
        (struct Clip){
            o->settings->view_x, s->y - height - 1, o->settings->view_width, height + 6 });
}

void
Overlays_DrawSpeechLines(struct Overlays* o)
{
    for( int i = 0; i < o->speech_line_count; i++ )
    {
        struct SpeechLine const* const s = &o->speech_lines[i];

        if( s->avoids_others )
            move_above_others(o->speech_lines, i);
        if( s->effect == OVERLAY_EFFECT_SCROLL )
            add_scrolling_text(o, s);
        else if( s->effect == OVERLAY_EFFECT_SLIDE )
            add_sliding_text(o, s);
        else
            add_line_text(o, s, s->x, s->y, (struct Clip){ 0 });
    }
    o->speech_line_count = 0;
}
