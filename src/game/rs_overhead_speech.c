#include "game/rs_overhead_speech.h"

#include "toridraw_font.h"
#include "toridraw_brightness.h"
#include "toridraw_hsl16.h"

#include <assert.h>
#include <math.h>
#include <string.h>

enum
{
    SWING_PIXELS = 5,
    SLIDE_CYCLES = 25, /* to come in, and as many to go */
    PATTERN_LENGTH_MAX = 8,
    /* The rainbow goes once through the 64 hues, at full saturation. */
    RAINBOW_HUES = 64,
    RAINBOW_SATURATION_AND_LIGHTNESS = 0x380 | 0x40
};

/* '0' to '9', then 'a' to 'z' (deob class645.field6931). */
static uint32_t const g_pattern_colours[36] = {
    16777215, 14942979, 16747520, 16772352, 32806,    2375822,  7547266,  16720268, 11884176,
    5261772,  10724259, 13970688, 15693351, 16577588, 494960,   2208255,  10178454, 16756679,
    13722276, 8105443,  16751190, 2543274,  7591918,  10246609, 10021057, 11894492, 2894892,
    9699842,  6371605,  13680896, 4882723,  14504,    8388736,  14025328, 10682978, 4004472,
};

bool
RS_OverheadSpeech_IsPattern(
    uint8_t const* pattern,
    int length)
{
    assert(pattern);
    if( length <= 0 || length > PATTERN_LENGTH_MAX )
        return false;
    for( int i = 0; i < length; i++ )
        if( pattern[i] >= sizeof(g_pattern_colours) / sizeof(g_pattern_colours[0]) )
            return false;
    return true;
}

void
RS_OverheadSpeech_LetterOffset(
    enum RS_SpeechEffect effect,
    int letter,
    int cycle,
    int cycles_shown,
    int* out_right,
    int* out_down)
{
    assert(out_right);
    assert(out_down);
    *out_right = 0;
    *out_down = 0;
    if( effect == RS_SPEECH_EFFECT_WAVE )
        *out_down = (int)(sin(cycle / 5.0 + letter / 2.0) * SWING_PIXELS);
    else if( effect == RS_SPEECH_EFFECT_WAVE2 )
    {
        *out_right = (int)(sin(cycle / 5.0 + letter / 5.0) * SWING_PIXELS);
        *out_down = (int)(sin(cycle / 5.0 + letter / 3.0) * SWING_PIXELS);
    }
    else if( effect == RS_SPEECH_EFFECT_SHAKE )
    {
        /* It calms down. */
        double const swing = 7.0 - cycles_shown / 8.0;

        *out_down = swing > 0.0 ? (int)(sin(cycle + letter / 1.5) * swing) : 0;
    }
}

int
RS_OverheadSpeech_SlideOffset(int cycles_shown)
{
    if( cycles_shown < SLIDE_CYCLES )
        return cycles_shown - SLIDE_CYCLES;
    if( cycles_shown > RS_SPEECH_CYCLES - SLIDE_CYCLES )
        return cycles_shown - (RS_SPEECH_CYCLES - SLIDE_CYCLES);
    return 0;
}

int
RS_OverheadSpeech_ScrollOffset(
    int text_width,
    int cycles_shown)
{
    return cycles_shown * (text_width + 2 * RS_SPEECH_SCROLL_HALF_WIDTH) / RS_SPEECH_CYCLES;
}

bool
RS_OverheadSpeech_HasLetterColours(
    int colour,
    int pattern_length)
{
    return colour == RS_SPEECH_COLOUR_RAINBOW || pattern_length > 0;
}

uint32_t
RS_OverheadSpeech_LetterColourArgb(
    int colour,
    uint8_t const* pattern,
    int pattern_length,
    int letter,
    int letters)
{
    assert(RS_OverheadSpeech_HasLetterColours(colour, pattern_length));
    assert(letter >= 0);
    assert(letter < letters);
    if( colour == RS_SPEECH_COLOUR_RAINBOW )
    {
        int const hue = (int)((float)letter / (float)letters * RAINBOW_HUES);

        return 0xff000000u | (uint32_t)ToriDraw_Hsl16ToDefaultRgb(
                                 (uint16_t)(hue << 10 | RAINBOW_SATURATION_AND_LIGHTNESS));
    }
    assert(pattern);
    /* The pattern is stretched over the line. */
    return 0xff000000u | g_pattern_colours[pattern[(
                             int)((float)letter * ((float)pattern_length / (float)letters))]];
}

int
RS_OverheadSpeech_CopyLetter(
    char const* escaped,
    int at,
    char out[8])
{
    unsigned char drawn = 0;
    int size;

    assert(escaped);
    assert(at >= 0);
    assert(out);
    if( !escaped[at] )
        return 0;
    size = ToriDraw_FontMarkupTokenLength(escaped, (int)strlen(escaped), at, &drawn);
    if( size == 0 || size >= 8 )
        /* No token: one character of UTF-8. */
        for( size = 1; ((unsigned char)escaped[at + size] & 0xc0) == 0x80; )
            size++;
    assert(size < 8);
    memcpy(out, escaped + at, (size_t)size);
    out[size] = '\0';
    return size;
}
