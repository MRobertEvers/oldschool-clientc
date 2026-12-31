/*
 * What is another on a phone, without a game: `make -C v4 test-phone_alone`. How large the canvas
 * is on which glass, when the on-screen keyboard comes and goes, by how much all is lifted over it,
 * and how the mark of a tap runs. Who the client is, and that everybody hears of it, is in
 * mobile_test.c.
 */
#include "phone/phone.h"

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

/* The first five are of v3's own log, for a recording made on a phone. The last two are phones. */
static struct
{
    int width;
    int height;
    int density;
    int canvas_width;
    int canvas_height;
} const k_canvas[] = {
    { 765,  503,  100, 859,  565 },
    { 1000, 560,  100, 900,  504 },
    { 1280, 720,  100, 1094, 615 },
    { 1024, 768,  100, 1101, 825 },
    { 1512, 949,  100, 1095, 687 },
    { 1280, 720,  200, 895,  503 },
    { 2220, 1080, 300, 1037, 504 },
};

static void
test_canvas(void)
{
    for( size_t i = 0; i < sizeof(k_canvas) / sizeof(k_canvas[0]); i++ )
    {
        int width = 0;
        int height = 0;

        Phone_ComputeCanvasSize(
            k_canvas[i].width, k_canvas[i].height, k_canvas[i].density, 503, &width, &height);
        if( width != k_canvas[i].canvas_width || height != k_canvas[i].canvas_height )
            printf("%dx%d: %dx%d\n", k_canvas[i].width, k_canvas[i].height, width, height);
        CHECK(width == k_canvas[i].canvas_width);
        CHECK(height == k_canvas[i].canvas_height);
    }
}

static struct Phone
make_phone(bool is_phone)
{
    struct ClientTypeSources const facts = {
        .is_phone = is_phone, .has_touch = is_phone, .revision_type = -1, .revision_mobile = -1
    };
    struct Phone p = { 0 };

    Phone_ChooseClientType(&p, &facts);
    return p;
}

static void
test_keyboard(void)
{
    struct Phone p = make_phone(true);
    bool shown = true;

    CHECK(!Phone_TakeKeyboardRequest(&p, false, &shown));
    CHECK(Phone_TakeKeyboardRequest(&p, true, &shown)); /* a field of the title */
    CHECK(shown);
    CHECK(!Phone_TakeKeyboardRequest(&p, true, &shown));
    CHECK(!Phone_IsKeyboardUp(&p));
    CHECK(Phone_SetKeyboardHeight(&p, 200));
    CHECK(!Phone_SetKeyboardHeight(&p, 200));
    CHECK(Phone_IsKeyboardUp(&p));
    Phone_RepeatKeyboardRequest(&p); /* the player put it away, and taps once more */
    CHECK(Phone_TakeKeyboardRequest(&p, true, &shown));
    CHECK(shown);
    CHECK(Phone_TakeKeyboardRequest(&p, false, &shown));
    CHECK(!shown);
    Phone_RequestKeyboard(&p, true);
    CHECK(Phone_TakeKeyboardRequest(&p, false, &shown));
    CHECK(shown);

    CHECK(Phone_ComputeKeyboardLift(100, 120, 300) == 0); /* it is above the keyboard */
    CHECK(Phone_ComputeKeyboardLift(280, 300, 300) == 8);
    CHECK(Phone_ComputeKeyboardLift(480, 500, 300) == 208);
    CHECK(
        Phone_ComputeKeyboardLift(20, 500, 300) ==
        20); /* higher than the screen is high: its top is seen */
}

/* So long the picture is seen, in cycles. */
static int
life_of(
    struct Phone* p,
    int first_frame)
{
    struct PhoneTapSprite at;
    int cycles = 0;
    int frame = first_frame;

    CHECK(Phone_FindTapSpriteFrame(p, 20, true, &at));
    CHECK(at.frame == first_frame);
    CHECK(at.trans == 0);
    for( ; Phone_FindTapSpriteFrame(p, 20, true, &at); cycles++ )
    {
        CHECK(at.x == 40);
        CHECK(at.y == 50);
        CHECK(at.frame >= frame);
        CHECK(at.frame < first_frame + 10);
        frame = at.frame;
        CHECK(Phone_AdvanceTapMark(p));
    }
    CHECK(frame == first_frame + 9);
    return cycles;
}

static void
test_tap(void)
{
    struct Phone p = make_phone(true);
    struct Phone desk = make_phone(false);
    struct PhoneTapSprite at;
    struct PhoneTapTextBox words;
    int cycles = 0;

    CHECK(p.client_type == 7);
    CHECK(desk.client_type == 10);
    CHECK(!Phone_AdvanceTapMark(&p));
    CHECK(!Phone_FindTapSpriteFrame(&p, 20, true, &at));
    CHECK(!Phone_FindTapText(&p));
    Phone_StartTapMark(&p, "", 40, 50); /* a walk: the first run of frames, and no words */
    CHECK(!Phone_FindTapText(&p));
    CHECK(life_of(&p, 0) == 10);
    Phone_StartTapMark(&desk, "", 40, 50);
    CHECK(life_of(&desk, 0) == 20);

    Phone_StartTapMark(&p, "Take Bones", 40, 50);
    CHECK(strcmp(Phone_FindTapText(&p), "Take Bones") == 0);
    words = Phone_LayOutTapText(&p, 60, 30, 800, true);
    CHECK(words.x == 55);
    CHECK(words.width == 66);
    CHECK(words.text_x == 88);
    CHECK(words.trans == 0);
    CHECK(Phone_LayOutTapText(&p, 60, 30, 60, true).x == 40 - 15 - 66); /* no room at the right */
    CHECK(life_of(&p, 10) == 10);
    for( cycles = 10; Phone_FindTapText(&p); cycles++ )
    {
        words = Phone_LayOutTapText(&p, 60, 30, 800, true);
        CHECK((words.trans > 0) == (cycles > 20));
        CHECK(Phone_LayOutTapText(&p, 60, 30, 800, false).trans == 0);
        CHECK(Phone_AdvanceTapMark(&p));
    }
    CHECK(cycles == 40);
}

int
main(void)
{
    test_canvas();
    test_keyboard();
    test_tap();
    printf("phone_alone: PASS\n");
    return 0;
}
