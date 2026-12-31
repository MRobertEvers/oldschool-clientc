#include "phone/phone.h"

#include "platform/device_caps.h"
#include "ui/torirs_chrome_inkwell.h"

#include <assert.h>
#include <stddef.h>

enum
{
    CLIENT_TYPE_PHONE = 7,
    CLIENT_TYPE_IPHONE = 8,
    CLIENT_TYPE_DESKTOP = 10,
    PLATFORM_ANDROID = 2, /* in the login block */
    PLATFORM_APPLE = 3,
    CYCLE_MS = 20,

    /* The mobile toplevel (601) puts a window beside its side panel. In fewer columns than PANEL it
     * has no room for that; a tablet gets as many as Jagex's app has on a phone. */
    COLUMNS_PANEL = 859,
    COLUMNS_FULL = 1092,
    TABLET_POINTS = 600, /* so high on its side, a device is no phone */

    FIELD_MARGIN = 8, /* between what is typed into and the keyboard */

    TAP_TEXT_CYCLES = 40,
    TAP_TEXT_FADES_AT = 20,
    TAP_TEXT_HEIGHT = 18,
    TAP_TEXT_BASELINE = 13,
    TAP_TEXT_MARGINS = 6
};

/* ---- who it is ---- */

void
Phone_ChooseClientType(
    struct Phone* p,
    struct ClientTypeSources const* facts)
{
    int type;

    assert(p);
    assert(facts);
    p->mobile = facts->is_phone;
    type = facts->is_phone ? CLIENT_TYPE_PHONE : CLIENT_TYPE_DESKTOP;
    if( facts->revision_type >= 0 )
        type = facts->revision_type;
    if( facts->revision_mobile >= 0 )
        p->mobile = facts->revision_mobile;
    if( facts->manifest_type > 0 )
        type = facts->manifest_type;
    if( facts->manifest_mobile )
        p->mobile = facts->manifest_mobile > 0;
    if( facts->recorded_type )
        type = facts->recorded_type;
    if( facts->recorded_mobile )
        p->mobile = facts->recorded_mobile > 0;
    p->client_type = type;
    p->has_touch = DeviceCaps_TouchUiRule(type, p->mobile, facts->has_touch, NULL) != 0;
    TextInputGate_Reset(&p->keyboard);
}

int
Phone_FindLoginPlatform(struct Phone const* p)
{
    assert(p);
    if( !p->mobile )
        return 0;
    return p->client_type == CLIENT_TYPE_IPHONE ? PLATFORM_APPLE : PLATFORM_ANDROID;
}

/* ---- the canvas ---- */

/* (v3 adds a strip at the right edge, if there is one when a script sets the scale: which at a
 * login is a column of the welcome screen, and all is smaller by it from then on.) */
void
Phone_ComputeCanvasSize(
    int glass_width,
    int glass_height,
    int density_percent,
    int rows,
    int* width,
    int* height)
{
    int const w = glass_width;
    int const h = glass_height;
    int columns = COLUMNS_FULL;
    int percent;

    assert(density_percent > 0);
    assert(width);
    assert(height);
    if( h * 100 / density_percent < TABLET_POINTS )
        columns = w * rows / h;
    if( columns > COLUMNS_FULL )
        columns = COLUMNS_FULL;
    if( columns < COLUMNS_PANEL )
        columns = COLUMNS_PANEL;
    percent = w * 100 / columns;
    if( h * 100 / rows < percent )
        percent = h * 100 / rows;
    if( percent < 1 )
        percent = 1;
    *width = w * 100 / percent > columns ? w * 100 / percent : columns;
    *height = h * 100 / percent > rows ? h * 100 / percent : rows;
}

/* ---- the on-screen keyboard ---- */

void
Phone_RequestKeyboard(
    struct Phone* p,
    bool shown)
{
    assert(p);
    TextInputGate_SetScriptRequest(&p->keyboard, shown);
    TextInputGate_Invalidate(&p->keyboard);
}

void
Phone_RepeatKeyboardRequest(struct Phone* p)
{
    assert(p);
    TextInputGate_Invalidate(&p->keyboard);
}

bool
Phone_TakeKeyboardRequest(
    struct Phone* p,
    bool is_typing,
    bool* shown)
{
    int on = 0;

    assert(p);
    assert(shown);
    if( !TextInputGate_Take(&p->keyboard, TextInputGate_Wanted(&p->keyboard, is_typing), &on) )
        return false;
    *shown = on != 0;
    return true;
}

bool
Phone_SetKeyboardHeight(
    struct Phone* p,
    int rows)
{
    assert(p);
    return TextInputGate_SetKeyboardInset(&p->keyboard, rows) != 0;
}

bool
Phone_IsKeyboardUp(struct Phone const* p)
{
    assert(p);
    return TextInputGate_KeyboardInset(&p->keyboard) > 0;
}

int
Phone_ComputeKeyboardLift(
    int top,
    int bottom,
    int edge)
{
    int lift = bottom + FIELD_MARGIN - edge;

    lift = lift > top ? top : lift; /* but not over the upper edge */
    return lift < 0 ? 0 : lift;
}

/* ---- the mark of a tap ---- */

void
Phone_StartTapMark(
    struct Phone* p,
    char const* words,
    int x,
    int y)
{
    assert(p);
    assert(words);
    UIInk_Show(&p->ink, words[0] ? TORIRS_INKWELL_RED : TORIRS_INKWELL_YELLOW, p->has_touch, x, y);
    UIInk_SetText(&p->ink, words);
}

bool
Phone_AdvanceTapMark(struct Phone* p)
{
    assert(p);
    if( !UIInk_IsActive(&p->ink) )
        return false;
    UIInk_Tick(&p->ink, CYCLE_MS);
    return true;
}

/* Two cycles for each frame, a finger's tap one. */
bool
Phone_FindTapSpriteFrame(
    struct Phone const* p,
    int frames,
    bool fades,
    struct PhoneTapSprite* out)
{
    struct UIInk const* const ink = &p->ink;
    int const run = frames / 2;
    int const life_ms = (run * 2 > 20 ? run * 2 : 20) * CYCLE_MS / (ink->halve ? 2 : 1);

    assert(p);
    assert(out);
    if( !UIInk_IsActive(ink) || run < 1 || ink->cycle >= life_ms )
        return false;
    *out = (struct PhoneTapSprite){
        .x = ink->x,
        .y = ink->y,
        .frame = (ink->colour == TORIRS_INKWELL_RED ? run : 0) + ink->cycle * run / life_ms,
        .trans = fades ? 255 * ink->cycle / life_ms : 0,
    };
    return true;
}

char const*
Phone_FindTapText(struct Phone const* p)
{
    assert(p);
    return UIInk_IsActive(&p->ink) && p->ink.text[0] && p->ink.cycle / CYCLE_MS < TAP_TEXT_CYCLES
               ? p->ink.text
               : NULL;
}

struct PhoneTapTextBox
Phone_LayOutTapText(
    struct Phone const* p,
    int text_width,
    int picture_width,
    int canvas_width,
    bool fades)
{
    struct UIInk const* const ink = &p->ink;
    int const cycle = ink->cycle / CYCLE_MS;
    int const width = text_width + TAP_TEXT_MARGINS;
    int const half = picture_width / 2;
    int const left = ink->x <= canvas_width / 2 ? ink->x + half : ink->x - half - width;

    assert(Phone_FindTapText(p));
    return (struct PhoneTapTextBox){
        .x = left,
        .y = ink->y,
        .width = width,
        .height = TAP_TEXT_HEIGHT,
        .text_x = left + width / 2,
        .text_y = ink->y + TAP_TEXT_BASELINE,
        .trans = fades && cycle > TAP_TEXT_FADES_AT
                     ? 255 * (cycle - TAP_TEXT_FADES_AT) / (TAP_TEXT_CYCLES - TAP_TEXT_FADES_AT)
                     : 0,
    };
}
