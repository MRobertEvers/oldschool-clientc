/*
 * The letters of a line over a head (game/rs_overhead_speech.h) against deob
 * Statics.method6278, class671 and class645.
 *
 * Run: make -C src test-overhead-speech
 */
#include "game/rs_overhead_speech.h"
#include "toridraw_hsl16.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static void
test_offsets(void)
{
    int right;
    int down;
    int moved = 0;

    /* sin(1/2) * 5 = 2.39; sin(2/2 + 1) * 5 = 4.54 */
    RS_OverheadSpeech_LetterOffset(RS_SPEECH_EFFECT_WAVE, 1, 0, 0, &right, &down);
    CHECK(right == 0 && down == 2);
    RS_OverheadSpeech_LetterOffset(RS_SPEECH_EFFECT_WAVE, 2, 5, 0, &right, &down);
    CHECK(right == 0 && down == 4);
    /* sin(5/5) * 5 = 4.2; sin(5/3) * 5 = 4.97 */
    RS_OverheadSpeech_LetterOffset(RS_SPEECH_EFFECT_WAVE2, 5, 0, 0, &right, &down);
    CHECK(right == 4 && down == 4);
    /* A shake is over after 56 cycles. */
    for( int cycle = 0; cycle < 60; cycle++ )
    {
        RS_OverheadSpeech_LetterOffset(RS_SPEECH_EFFECT_SHAKE, 3, cycle, 0, &right, &down);
        CHECK(right == 0 && abs(down) <= 7);
        moved |= down;
        RS_OverheadSpeech_LetterOffset(RS_SPEECH_EFFECT_SHAKE, 3, cycle, 56, &right, &down);
        CHECK(down == 0);
        RS_OverheadSpeech_LetterOffset(RS_SPEECH_EFFECT_NONE, 3, cycle, 0, &right, &down);
        CHECK(right == 0 && down == 0);
    }
    CHECK(moved);
    CHECK(RS_OverheadSpeech_SlideOffset(0) == -25);
    CHECK(RS_OverheadSpeech_SlideOffset(25) == 0);
    CHECK(RS_OverheadSpeech_SlideOffset(125) == 0);
    CHECK(RS_OverheadSpeech_SlideOffset(150) == 25);
    CHECK(RS_OverheadSpeech_ScrollOffset(50, 0) == 0);
    CHECK(RS_OverheadSpeech_ScrollOffset(50, 150) == 150);
}

static void
test_colours(void)
{
    static uint8_t const k_two[] = { 0, 9 };
    static uint8_t const k_bad[] = { 0, 36 };

    CHECK(RS_OverheadSpeech_IsPattern(k_two, 2));
    CHECK(!RS_OverheadSpeech_IsPattern(k_bad, 2));
    CHECK(!RS_OverheadSpeech_IsPattern(k_two, 0));
    CHECK(!RS_OverheadSpeech_HasLetterColours(11, 0));
    CHECK(RS_OverheadSpeech_HasLetterColours(12, 0));
    CHECK(RS_OverheadSpeech_HasLetterColours(14, 2));
    /* Two colours over five letters: the first three, the last two. */
    for( int i = 0; i < 5; i++ )
        CHECK(
            RS_OverheadSpeech_LetterColourArgb(14, k_two, 2, i, 5) ==
            (i < 3 ? 0xffffffffu : 0xff5049ccu));
    /* The rainbow begins at hue 0 and is another colour at each of 8 letters. */
    for( int i = 0; i < 8; i++ )
    {
        uint32_t const is = RS_OverheadSpeech_LetterColourArgb(12, NULL, 0, i, 8);

        CHECK(is == (0xff000000u | (uint32_t)ToriDraw_Hsl16ToRgb((uint16_t)(i * 8 << 10 | 0x3c0))));
        CHECK(i == 0 || is != RS_OverheadSpeech_LetterColourArgb(12, NULL, 0, i - 1, 8));
    }
}

static void
test_letters(void)
{
    static char const k_line[] = "a<lt>\xc3\xa9 <gt>";
    static char const* const k_letters[] = { "a", "<lt>", "\xc3\xa9", " ", "<gt>" };
    char letter[8];
    int at = 0;

    for( int i = 0; i < 5; i++ )
    {
        int const size = RS_OverheadSpeech_CopyLetter(k_line, at, letter);

        CHECK(size == (int)strlen(k_letters[i]));
        CHECK(strcmp(letter, k_letters[i]) == 0);
        at += size;
    }
    CHECK(RS_OverheadSpeech_CopyLetter(k_line, at, letter) == 0);
}

int
main(void)
{
    ToriDraw_InitHsl16();
    test_offsets();
    test_colours();
    test_letters();
    printf("overhead-speech: passed\n");
    return 0;
}
