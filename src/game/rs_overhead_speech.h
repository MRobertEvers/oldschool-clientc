#ifndef RS_OVERHEAD_SPEECH_H
#define RS_OVERHEAD_SPEECH_H

/*
 * How each letter of a line over a head is shown in OldSchool: where a line
 * that waves puts it, and which colour it has in one of many colours. Pure
 * arithmetic (deob Statics.method6278, class671, class645); whoever draws the
 * line asks for each letter. The one-coloured lines are
 * RS_Chat_EffectColourArgb's.
 */
#include <stdbool.h>
#include <stdint.h>

/* A chat line's effect, as MESSAGE_PUBLIC and PLAYER_INFO number it. */
enum RS_SpeechEffect
{
    RS_SPEECH_EFFECT_NONE,
    RS_SPEECH_EFFECT_WAVE,
    RS_SPEECH_EFFECT_WAVE2,
    RS_SPEECH_EFFECT_SHAKE,
    RS_SPEECH_EFFECT_SCROLL,
    RS_SPEECH_EFFECT_SLIDE,
};

enum
{
    RS_SPEECH_CYCLES = 150,           /* a line is over the head so long */
    RS_SPEECH_SCROLL_HALF_WIDTH = 50, /* of the window that a scrolling line passes */
    RS_SPEECH_COLOUR_RAINBOW = 12,
};

/** Whether these are the numbers of 1 to 8 pattern colours. A line whose are
 *  not is shown as one without (deob Statics.method5294). */
bool
RS_OverheadSpeech_IsPattern(
    uint8_t const* pattern,
    int length);

/** Pixels that a wave, a wave2 or a shake moves letter `letter` off its place.
 *  `cycle`: the client's; `cycles_shown`: since the line was said. */
void
RS_OverheadSpeech_LetterOffset(
    enum RS_SpeechEffect effect,
    int letter,
    int cycle,
    int cycles_shown,
    int* out_right,
    int* out_down);

/** Pixels that a slide moves the whole line down, less than 0 while it comes. */
int
RS_OverheadSpeech_SlideOffset(int cycles_shown);

/** Pixels that a scrolling line, `text_width` wide, has gone to the left. */
int
RS_OverheadSpeech_ScrollOffset(
    int text_width,
    int cycles_shown);

/** Whether the letters of a line in this colour have colours of their own. */
bool
RS_OverheadSpeech_HasLetterColours(
    int colour,
    int pattern_length);

/** The colour of letter `letter` of `letters`, of such a line. */
uint32_t
RS_OverheadSpeech_LetterColourArgb(
    int colour,
    uint8_t const* pattern,
    int pattern_length,
    int letter,
    int letters);

/** The letter at `escaped[at]`, as text that draws it alone: `<lt>` is one.
 *  Returns the bytes it takes there, 0 at the end. */
int
RS_OverheadSpeech_CopyLetter(
    char const* escaped,
    int at,
    char out[8]);

#endif
