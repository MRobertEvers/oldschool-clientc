/*
 * What is said over the heads (overlays/speech.c): `make -C v4 test-overlays_alone`.
 * The module by itself, with a font whose every letter is 8 pixels wide. What is expected was
 * worked out by hand from Client.java, entityOverlays, and PixFont.java.
 */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "overlays/overlays.h"
#include "toridraw_font.h"
#include "toridraw_hsl16.h"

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

enum
{
    LETTER = 8,
    HEIGHT = 12,
    RED = 0xffff0000
};

static struct Overlays g_o;
static struct ToriDraw_Font g_font = { .line_height = HEIGHT };
static struct OverlaysSettings g_look = {
    .view_x = 4, .view_y = 4, .view_width = 512, .view_height = 334, .bold = { 9, &g_font }
};

static void
begin(void)
{
    Overlays_BeginFrame(&g_o, &g_look);
}

static void
speak(
    int x,
    int y,
    char const* text,
    enum OverlayEffect effect,
    int left)
{
    struct OverlayActor const a = {
        .head = { true, x, y },
        .speech = text,
        .speech_colour = RED,
        .speech_effect = effect,
        .speech_cycles_left = left,
    };

    (void)Overlays_AddActor2004(&g_o, &a);
}

/* Each text is there twice, black and one lower first. */
static struct UITreeEntityOverlay const*
text_at(int number)
{
    struct UITreeEntityOverlay const* const under = &g_o.items[2 * number];
    struct UITreeEntityOverlay const* const is = under + 1;

    CHECK(2 * number + 1 < g_o.count);
    CHECK(is->kind == UITREE_ENTITY_OVERLAY_TEXT);
    CHECK(strcmp(under->text, is->text) == 0);
    CHECK(under->x == is->x);
    CHECK(under->y == is->y + 1);
    CHECK(under->color == 0xff000000);
    return is;
}

static void
test_room(void)
{
    begin();
    speak(100, 100, "first", OVERLAY_EFFECT_NONE, 150);
    speak(110, 104, "second", OVERLAY_EFFECT_NONE, 150); /* over it */
    speak(105, 95, "third", OVERLAY_EFFECT_NONE, 150);   /* over both, one after the other */
    speak(300, 100, "far", OVERLAY_EFFECT_NONE, 150);
    Overlays_EndFrame(&g_o);
    CHECK(g_o.count == 8);
    CHECK(text_at(0)->y == 100);
    CHECK(text_at(1)->y == 100 - HEIGHT);
    CHECK(text_at(2)->y == 100 - 2 * HEIGHT);
    CHECK(text_at(3)->y == 100);
    CHECK(text_at(3)->color == RED);
    /* The last one goes up from the second, and there it meets the first. */
    begin();
    speak(100, 85, "upper", OVERLAY_EFFECT_NONE, 150);
    speak(100, 100, "lower", OVERLAY_EFFECT_NONE, 150);
    speak(100, 104, "last", OVERLAY_EFFECT_NONE, 150);
    Overlays_EndFrame(&g_o);
    CHECK(text_at(1)->y == 100);
    CHECK(text_at(2)->y == 85 - HEIGHT);
    printf("ok   words that would lie over others stand above them\n");
}

static void
test_letters(void)
{
    static enum OverlayEffect const k_moves[] = { OVERLAY_EFFECT_WAVE,
                                                  OVERLAY_EFFECT_WAVE2,
                                                  OVERLAY_EFFECT_SHAKE };
    bool moved[3] = { false };

    for( int i = 0; i < 3; i++ )
        for( g_look.cycle = 0; g_look.cycle < 60; g_look.cycle++ )
        {
            begin();
            speak(200, 100, "ab cd", k_moves[i], 150);
            Overlays_EndFrame(&g_o);
            CHECK(g_o.count == 2 * 4); /* no blank */
            for( int k = 0; k < 4; k++ )
            {
                struct UITreeEntityOverlay const* const is = text_at(k);
                int const place = 200 - 5 * LETTER / 2 + (k < 2 ? k : k + 1) * LETTER + LETTER / 2;
                int const swing = k_moves[i] == OVERLAY_EFFECT_SHAKE ? 7 : 5;

                CHECK(strlen(is->text) == 1);
                CHECK(abs(is->y - 105) <= swing);
                CHECK(abs(is->x - place) <= (k_moves[i] == OVERLAY_EFFECT_WAVE2 ? 5 : 0));
                moved[i] |= is->y != 105;
            }
        }
    CHECK(moved[0] && moved[1] && moved[2]);
    /* It calms down. */
    begin();
    speak(200, 100, "abcd", OVERLAY_EFFECT_SHAKE, 150 - 56);
    Overlays_EndFrame(&g_o);
    for( int k = 0; k < 4; k++ )
        CHECK(text_at(k)->y == 105);
    g_look.cycle = 0;
    printf("ok   a wave, one both ways, and a shake that calms down: letter by letter\n");
}

static void
test_windows(void)
{
    struct UITreeEntityOverlay const* is;
    int const width = 5 * LETTER;

    begin();
    speak(200, 100, "scrol", OVERLAY_EFFECT_SCROLL, 150);
    Overlays_EndFrame(&g_o);
    is = text_at(0);
    CHECK(is->x - width / 2 == 250); /* it is about to come in from the right */
    CHECK(is->clip_x == 150);
    CHECK(is->clip_w == 100);
    begin();
    speak(200, 100, "scrol", OVERLAY_EFFECT_SCROLL, 0);
    Overlays_EndFrame(&g_o);
    CHECK(text_at(0)->x + width / 2 == 150); /* and has gone out on the left */
    for( int gone = 0; gone <= 150; gone++ )
    {
        begin();
        speak(200, 100, "slide", OVERLAY_EFFECT_SLIDE, 150 - gone);
        Overlays_EndFrame(&g_o);
        is = text_at(0);
        CHECK(is->y == 100 + (gone < 25 ? gone - 25 : gone > 125 ? gone - 125 : 0));
        CHECK(is->clip_y == 100 - HEIGHT - 1);
        CHECK(is->clip_y + is->clip_h == 105);
        CHECK(is->clip_w == 512);
    }
    printf("ok   one that scrolls through a window, one that slides in and out\n");
}

static void
test_plain(void)
{
    g_look.plain_speech = true;
    begin();
    speak(200, 100, "plain", OVERLAY_EFFECT_WAVE, 150);
    Overlays_EndFrame(&g_o);
    CHECK(g_o.count == 2);
    CHECK(text_at(0)->y == 100);
    CHECK(text_at(0)->color == 0xffffff00);
    g_look.plain_speech = false;
    begin();
    for( int i = 0; i < MAX_SPEECH_LINES + 5; i++ )
        speak(200, 3000, "many", OVERLAY_EFFECT_NONE, 150);
    Overlays_EndFrame(&g_o);
    CHECK(g_o.count == 2 * MAX_SPEECH_LINES);
    printf("ok   the player's setting: yellow and still; and no more than %d\n", MAX_SPEECH_LINES);
}

/* The same by today's client: it has no markup to escape, stays where it is, and may have a colour
 * for each letter. */
static void
speak_today(
    char const* text,
    enum OverlayEffect effect,
    struct SpeechColours colours,
    int left)
{
    struct OverlayActor const a = {
        .head = { true, 200, 100 },
        .speech = text,
        .speech_colour = RED,
        .speech_effect = effect,
        .speech_letter_colours = colours,
        .speech_cycles_left = left,
    };

    (void)Overlays_AddActor(&g_o, &a);
}

static void
test_today(void)
{
    static struct SpeechColours const k_none = { 0 };
    static struct SpeechColours const k_two = {
        .colour = 14, .pattern_length = 2, .pattern = { 1, 4 }
    };
    static struct SpeechColours const k_rainbow = { .colour = 12 };
    bool moved = false;

    for( g_look.cycle = 0; g_look.cycle < 60; g_look.cycle++ )
    {
        begin();
        speak_today("a<lt>b", OVERLAY_EFFECT_WAVE, k_none, 150);
        speak_today("still", OVERLAY_EFFECT_NONE, k_none, 150);
        Overlays_EndFrame(&g_o);
        CHECK(g_o.count == 2 * 4);
        CHECK(strcmp(text_at(1)->text, "<lt>") == 0);
        for( int k = 0; k < 3; k++ )
        {
            CHECK(text_at(k)->x == 200 - 3 * LETTER / 2 + k * LETTER + LETTER / 2);
            CHECK(abs(text_at(k)->y - 100) <= 5);
            CHECK(text_at(k)->color == RED);
            moved |= text_at(k)->y != 100;
        }
        CHECK(text_at(3)->y == 100); /* over the other */
    }
    CHECK(moved);
    begin();
    speak_today("four", OVERLAY_EFFECT_NONE, k_two, 150);
    speak_today("four", OVERLAY_EFFECT_SCROLL, k_rainbow, 75);
    Overlays_EndFrame(&g_o);
    CHECK(g_o.count == 2 * 8);
    CHECK(text_at(0)->color == text_at(1)->color && text_at(2)->color == text_at(3)->color);
    CHECK(text_at(1)->color != text_at(2)->color);
    CHECK(text_at(0)->y == 100);
    for( int k = 4; k < 8; k++ )
    {
        CHECK(text_at(k)->clip_x == 150 && text_at(k)->clip_w == 100);
        CHECK(k == 4 || text_at(k)->color != text_at(k - 1)->color);
    }
    g_look.plain_speech = true;
    begin();
    speak_today("four", OVERLAY_EFFECT_WAVE, k_rainbow, 75);
    Overlays_EndFrame(&g_o);
    CHECK(g_o.count == 2 && text_at(0)->color == 0xffffff00);
    g_look.plain_speech = false;
    g_look.cycle = 0;
    printf("ok   today's: waves, patterns and the rainbow, letter by letter\n");
}

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    for( int i = 0; i < 256; i++ )
        g_font.draw_width[i] = LETTER;
    for( int i = 0; i <= TORIDRAW_FONT_GLYPH_COUNT; i++ )
        g_font.advance[i] = LETTER;
    ToriDraw_InitHsl16();
    Overlays_Init(&g_o);
    test_room();
    test_letters();
    test_windows();
    test_plain();
    test_today();
    Overlays_Free(&g_o);
    printf("overlays_alone: PASS\n");
    return 0;
}
