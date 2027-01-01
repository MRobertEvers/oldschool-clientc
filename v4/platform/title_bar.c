#include "platform/title_bar.h"

#include "platform/platform_window.h"

#include <assert.h>
#include <stddef.h>

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
void
TitleBar_InstallInWindow(struct PlatformWindow* window)
{
    (void)window;
}

void
TitleBar_Close(void)
{}
#else
#include "ui/torirs_chrome_icons.h"
#include "ui/torirs_chrome_native_colors.h"
#include "ui/torirs_chrome_picture.h"
#include "ui/torirs_chrome_raster.h"
#include "ui/torirs_chrome_scale_q.h"
#include "ui/uitree_debug_overlay.h"
#if defined(__APPLE__)
#include "platform/platform_macos_chrome.h"
#endif

#define BAR_TITLE "ToriRS"
#define INK_WITHOUT_FOCUS 0xFF6E7579u

/* In dp. A button is as wide as the rail, so that the last one stands over its icons. */
enum
{
    BAR_HEIGHT = 32,
    BUTTON_WIDTH = NATIVE_RAIL_W,
    PLATE_WIDTH = 36,
    PLATE_HEIGHT = 24,
    PLATE_RADIUS = 7,
    TITLE_LEFT = 14
};

/* From the right. */
static int const k_buttons[] = { PLATFORM_TITLE_CLOSE,
                                 PLATFORM_TITLE_MAXIMISE,
                                 PLATFORM_TITLE_MINIMISE };
enum
{
    BUTTONS = sizeof(k_buttons) / sizeof(k_buttons[0])
};

/* Made with the first picture: it keeps the letters it has drawn. */
static struct ToriRSChromeRaster* g_raster;
static struct ToriRSChromePaint g_paint;

static int
to_pixels(
    struct PlatformTitleBarState const* state,
    int dp)
{
    return dp * state->dp_milli / 1000;
}

static int
find_text_scale(struct PlatformTitleBarState const* state)
{
    int const q = state->dp_milli * TORIRS_CHROME_SCALE_Q_ONE / 1000;

    return q < TORIRS_CHROME_SCALE_Q_MIN   ? TORIRS_CHROME_SCALE_Q_MIN
           : q > TORIRS_CHROME_SCALE_Q_MAX ? TORIRS_CHROME_SCALE_Q_MAX
                                           : q;
}

int
TitleBar_FindButton(
    struct PlatformTitleBarState const* state,
    int x,
    int y)
{
    assert(state);
    int const width = to_pixels(state, BUTTON_WIDTH);

    if( y < 0 || y >= state->height || x < 0 || x >= state->width || width <= 0 )
        return PLATFORM_TITLE_NONE;
    int const from_right = (state->width - 1 - x) / width;

    return from_right < BUTTONS ? k_buttons[from_right] : PLATFORM_TITLE_NONE;
}

static void
write_text(
    struct PlatformTitleBarState const* state,
    int font,
    int x,
    uint32_t colour,
    char const* text)
{
    int const q = find_text_scale(state);
    int const top = (state->height - ToriRSChrome_FontLineBoxQ(font, q)) / 2;

    ToriRSChromePaint_Text(
        &g_paint, font, q, x, top + ToriRSChrome_FontLineHeightQ(font, q), colour, text);
}

static void
draw_button(
    struct PlatformTitleBarState const* state,
    int part,
    int x)
{
    bool const is_lit = state->hovered == part && (!state->pressed || state->pressed == part);
    bool const is_alert = is_lit && part == PLATFORM_TITLE_CLOSE;
    int const width = to_pixels(state, BUTTON_WIDTH);
    int const plate_width = to_pixels(state, PLATE_WIDTH);
    int const plate_height = to_pixels(state, PLATE_HEIGHT);
    char const* const icon = part == PLATFORM_TITLE_CLOSE      ? TORIRS_CHROME_ICON_CLOSE
                             : part == PLATFORM_TITLE_MINIMISE ? TORIRS_CHROME_ICON_MINUS
                             : state->maximised                ? TORIRS_CHROME_ICON_COPY
                                                               : TORIRS_CHROME_ICON_MAXIMISE;
    int const icon_width =
        ToriRSChrome_MeasureTextQ(TORIRS_CHROME_FONT_ICON, find_text_scale(state), icon);

    if( is_lit )
        ToriRSChromePaint_Fill(
            &g_paint,
            x + (width - plate_width) / 2,
            (state->height - plate_height) / 2,
            plate_width,
            plate_height,
            to_pixels(state, PLATE_RADIUS),
            is_alert ? NATIVE_C_ALERT : NATIVE_C_HOVER);
    write_text(
        state,
        TORIRS_CHROME_FONT_ICON,
        x + (width - icon_width) / 2,
        is_alert         ? NATIVE_C_ON_ACCENT
        : is_lit         ? NATIVE_C_INK_HOVER
        : state->focused ? NATIVE_C_INK
                         : INK_WITHOUT_FOCUS,
        icon);
}

void
TitleBar_PaintPixels(
    struct PlatformTitleBarState const* state,
    uint32_t* argb)
{
    assert(state);
    assert(argb);
    assert(state->width > 0);
    assert(state->height > 0);
    if( !g_raster )
        g_raster = ToriRSChromeRaster_New();
    ToriRSChromePaint_Begin(&g_paint);
    ToriRSChromePaint_Fill(&g_paint, 0, 0, state->width, state->height, 0, NATIVE_C_RAIL);
    write_text(
        state,
        TORIRS_CHROME_FONT_UI_BOLD,
        to_pixels(state, TITLE_LEFT),
        state->focused ? NATIVE_C_INK : INK_WITHOUT_FOCUS,
        BAR_TITLE);
    for( int i = 0; i < BUTTONS; i++ )
        draw_button(state, k_buttons[i], state->width - (i + 1) * to_pixels(state, BUTTON_WIDTH));
    ToriRSChromeRaster_Paint(
        g_raster, g_paint.words, g_paint.count, argb, state->width, state->height);
}

void
TitleBar_InstallInWindow(struct PlatformWindow* window)
{
    struct PlatformTitleBar const bar = {
        .height_dp = BAR_HEIGHT,
        .argb = NATIVE_C_RAIL,
        .part_at = TitleBar_FindButton,
        .paint = TitleBar_PaintPixels,
#if defined(__APPLE__)
        .style_native = PlatformMacChrome_StyleTitleBar,
#endif
    };

    PlatformWindow_SetTitleBar(window, &bar);
}

void
TitleBar_Close(void)
{
    ToriRSChromeRaster_Free(g_raster);
    g_raster = NULL;
    ToriRSChromePaint_Free(&g_paint);
    g_paint = (struct ToriRSChromePaint){ 0 };
    ToriRSChrome_AdvanceTablesFree(); /* it has measured its letters */
}
#endif
