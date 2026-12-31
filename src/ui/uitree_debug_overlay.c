#include "uitree_debug_overlay.h"
#include <assert.h>

/* The only includes with any content in them: `static const` advance tables,
 * the game faces' emitted by fontbake and the vendored UI faces' by
 * tools/chrome_ui_fonts.py. Nothing else in this file reaches outside the C
 * library — see the dependency note in the header. */
#include "uitree_debug_font_metrics.h"
#include "uitree_ui_font_metrics.h"
/* Macros only -- the authored geometry and palette this chrome shares with
 * every other presentation of the same model. See the note there on why no one
 * file owns them. */
#include "torirs_chrome_metrics.h"
/* Macros only: the one-character string of each icon in the icon face. */
#include "torirs_chrome_icons.h"

#include "mem/torirs_mem.h"
/* Inline arithmetic only, on the C library's math: the editor's pointer
 * convention, which the wheel over a MODELVIEW follows
 * (ToriRSChrome_WheelFrame). */
#include "editor/editor_pointer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the map editor's widgets (uitree_debug_overlay_widgets.u.c) ---------
 *
 * Defined in the file included at the bottom of this one; declared here so
 * the older code above can call into them where each new kind needs a say. */
static void dbg_ext_init(struct ToriRSChrome* ui);
static void* dbg_storage_make(struct ToriRSChrome* ui, size_t count, size_t size);
static int dbg_change_capacity(struct ToriRSChrome const* ui);
static void dbg_ext_forget(struct ToriRSChrome* ui, int widget);
static void dbg_copy_widget(
    struct ToriRSChrome* ui, int widget, char* dst, int cap, char const* src);
static int dbg_keycap_width(struct ToriRSChrome const* ui, char const* chord);
static void dbg_push_keycap(
    struct ToriRSChrome* ui,
    struct ToriRSChromeRect cap,
    char const* chord,
    uint32_t ink,
    struct ToriRSChromeRect clip);
static void dbg_note_truncation(
    struct ToriRSChrome* ui, int widget, int field, char const* src, int cap);
static int dbg_ext_width(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w);
static int dbg_ext_height(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w);
static int dbg_ext_draw(
    struct ToriRSChrome* ui,
    struct ToriRSChromeWidget* w,
    int widget,
    int row_x,
    int row_y,
    int row_h,
    int hovered,
    struct ToriRSChromeRect clip);
static void dbg_build_toolbar(struct ToriRSChrome* ui, struct ToriRSChromePanel* p);
static void dbg_build_tooltip(struct ToriRSChrome* ui);
static void dbg_dock_layout(struct ToriRSChrome* ui);
static void dbg_push_splitter(struct ToriRSChrome* ui, struct ToriRSChromePanel const* p);
static int dbg_split_at(struct ToriRSChrome const* ui, int x, int y);
static int dbg_modal_blocks(struct ToriRSChrome const* ui, int x, int y);
static int dbg_ext_mouse_down(struct ToriRSChrome* ui, int hit, int x, int y);
static int dbg_ext_mouse_move(struct ToriRSChrome* ui, int x, int y);
static void dbg_ext_hover(struct ToriRSChrome* ui, int hit, int x, int y);
static int dbg_ext_mouse_up(struct ToriRSChrome* ui, int x, int y);
static int dbg_ext_click(struct ToriRSChrome* ui, int hit, int x, int y);
static int dbg_ext_wheel(struct ToriRSChrome* ui, int x, int y, int delta);
static int dbg_title_press(struct ToriRSChrome* ui, int panel, int x, int y);
static int dbg_unmaximise_for_drag(struct ToriRSChrome* ui, int x, int y);
static int dbg_unmaximise_for_resize(struct ToriRSChrome* ui, int x, int y);
static int dbg_window_height(struct ToriRSChrome const* ui, struct ToriRSChromePanel const* p);
static int dbg_ext_secondary(struct ToriRSChrome* ui, int x, int y);
static int dbg_ext_key_char(struct ToriRSChrome* ui, int ch);
static int dbg_ext_key_edit(struct ToriRSChrome* ui, int key);
static void dbg_damage_surface(struct ToriRSChrome* ui);
static void dbg_focus_release(struct ToriRSChrome* ui);

/* The two names for one ceiling: the model's, which the widgets are clamped
 * against, and the authored one the CS2 and DOM presentations build their own
 * list from. They have to be the same number, and this is the one file that
 * can see both. */
_Static_assert(
    (int)TORIRS_CHROME_DROPDOWN_ROWS == (int)TORIRS_CHROME_M_DROP_LIST_ROWS,
    "chrome: the model's dropdown row ceiling is not the authored one");

/* ---- chrome metrics ------------------------------------------------------
 *
 * Client chrome, in the same category as UIMinimenu_LayoutFromLineBox: not
 * config, not content, no cache behind it. Everything derives from the two
 * baked fonts' line boxes so a different bake reflows rather than overlaps.
 *
 * Every one of them is a CHROME pixel, not a screen pixel: DBG_PX converts it
 * at the overlay's scale (ToriRSChrome_ScalePx, rounded once per metric), so
 * the whole of this table is one authored size that a HighDPI or scaled
 * display reads at 1.25x, 1.5x, 2x or 3x. Scale 1 is the identity, so the
 * numbers below are still literally the geometry a 1x chrome lays out.
 */

/**
 * A chrome pixel count at this overlay's scale: ONE metric, rounded once.
 *
 * Apply it to a metric, never to a position or a sum of metrics: at 1.5x,
 * DBG_PX(18) + DBG_PX(18) is 54 and DBG_PX(36) is 54 too, but DBG_PX(5) +
 * DBG_PX(5) is 16 against DBG_PX(10)'s 15, and a column laid out the second
 * way drifts off the grid its rows are on.
 *
 * Expands `ui`, exactly as DBG_DROP_ROW_H already did. That is deliberate:
 * every chrome metric is read inside a function that has the ToriRSChrome in
 * hand, so a site that does not have one fails to COMPILE rather than
 * silently laying itself out at 1x underneath text drawn at 3x. Scaled
 * geometry that goes wrong quietly is the failure mode worth designing out --
 * it looks like a rendering bug, not like a missing multiply.
 */
#define DBG_PX(px) ToriRSChrome_ScalePx(ui->scale_q, (px))
/** The chrome's hairline: every rule, rail and border inset is one of these.
 *  A 1px rule under a 3x font reads as a rendering fault, not as a border. */
#define DBG_RULE DBG_PX(1)

/** Inner left/right padding of a window panel's content column. */
#define DBG_PAD_X DBG_PX(TORIRS_CHROME_M_PAD)
/** Inner top/bottom padding of a window panel's content column. */
#define DBG_PAD_Y DBG_PX(TORIRS_CHROME_M_PAD)
/** Extra pixels between consecutive rows. */
#define DBG_ROW_GAP DBG_PX(TORIRS_CHROME_M_ROW_GAP)
/**
 * Height of every row in a window panel, whatever the row holds.
 *
 * Uniform, not font-derived per widget: a column whose rows are each as tall
 * as their own contents does not line its controls up, and a settings list
 * that does not line up is the one thing a settings list has to do. It is
 * still comfortably over the p12 line box, so nothing is cropped -- and a row
 * that genuinely needs more (an open colour picker) grows by an ADDEND below
 * itself rather than by breaking the grid.
 *
 * The host's override, else the theme's own, else the grid's
 * (ToriRSChromeTheme::row_h and row_h_base say why they are two keys).
 */
#define DBG_ROW_H                                                                                  \
    DBG_PX(ui->theme.row_h > 0        ? ui->theme.row_h                                            \
           : ui->theme.row_h_base > 0 ? ui->theme.row_h_base                                       \
                                      : TORIRS_CHROME_M_ROW_H)
/** The label column of a labelled row. Fixed -- see TORIRS_CHROME_M_LABEL_W. */
#define DBG_LABEL_W DBG_PX(TORIRS_CHROME_M_LABEL_W)
/**
 * Checkbox edge -- the size of the art it is wearing, and nothing else.
 *
 * The interfaces' on/off pair is a 17x17 sprite (`~script7859` sizes its
 * graphic `cc_setsize(17, 17)`) and the bordered well is an 18x18 one, and a
 * UI sprite drawn at anything but its baked size speckles, since the outline
 * is baked before the scale. So the control is sized to the art rather than
 * the art squeezed into a control -- which is why this reads the instance's
 * style instead of being one constant. The flat fallback box just inherits
 * whichever number came out.
 */
#define DBG_CHECK_SIZE DBG_PX(ToriRSChrome_CheckBoxMetric(ui->check_style))
/** Gap between a checkbox's mark and its label. */
#define DBG_CHECK_GAP DBG_PX(TORIRS_CHROME_M_CHECK_GAP)
/**
 * A LISTROW's switch: the hit box the 17x17 tick/cross is right-aligned in.
 *
 * Wider than the art on purpose -- the slack falls between the sprite and the
 * settings well to its left, where nothing is drawn, and it gives the switch a
 * press target that does not need the pointer on the glyph.
 */
/* A theme that draws switches needs room for a knob a finger can see. */
#define DBG_SWITCH_W 32
#define DBG_SWITCH_H 18
#define DBG_TOGGLE_W DBG_PX(ui->theme.switches ? DBG_SWITCH_W : TORIRS_CHROME_M_TOGGLE_W)
#define DBG_TOGGLE_H DBG_PX(ui->theme.switches ? DBG_SWITCH_H : TORIRS_CHROME_M_TOGGLE_H)
/** The room a checkbox's mark takes: the art, or the switch. */
#define DBG_CHECK_W (ui->theme.switches ? DBG_TOGGLE_W : DBG_CHECK_SIZE)
/** Edge of the settings affordance, and the air around each of the two. */
#define DBG_ROW_ICON DBG_PX(TORIRS_CHROME_M_ROW_ICON)
#define DBG_ROW_ICON_GAP DBG_PX(TORIRS_CHROME_M_ROW_ICON_GAP)
/** Gap between a roster row's name and the furniture that follows it. */
#define DBG_ROW_NAME_GAP DBG_PX(TORIRS_CHROME_M_ROW_NAME_GAP)
/** The three dots of a settings well: size, pitch, and the well's left inset. */
#define DBG_DOT DBG_PX(TORIRS_CHROME_M_DOT)
#define DBG_DOT_PITCH DBG_PX(TORIRS_CHROME_M_DOT_PITCH)
#define DBG_DOT_INSET DBG_PX(TORIRS_CHROME_M_DOT_INSET)
/** Left inset of the text inside a field box. */
#define DBG_INPUT_PAD_X DBG_PX(TORIRS_CHROME_M_FIELD_PAD_X)
/** Inset of a field's decoration: the arrow, the swatch, the focus ring. */
#define DBG_FIELD_INSET DBG_PX(TORIRS_CHROME_M_FIELD_INSET)
/** A text input never lays out narrower than this, even when empty. */
#define DBG_INPUT_MIN_W DBG_PX(60)
/** A multiline field's own two numbers -- the air above the first line inside
 *  its box, and the default line count. @see TORIRS_CHROME_M_TEXTAREA_ROWS. */
#define DBG_TEXTAREA_PAD_Y DBG_PX(TORIRS_CHROME_M_TEXTAREA_PAD_Y)
/** Lines one wrap may produce. A value of TORIRS_CHROME_INPUT_MAX newlines is
 *  that many lines plus the empty one after the last of them, and the wrap must
 *  never be handed a smaller ceiling than its input can reach -- a truncated
 *  wrap puts the caret on a line that is not where the glyphs are. */
#define DBG_TEXTAREA_LINES_MAX (TORIRS_CHROME_INPUT_MAX + 1)
/**
 * Lines one explanatory LABEL row may wrap to. @see dbg_label_wrap_w.
 *
 * A ceiling and not a budget: a label row grows the panel it is in, so an
 * unbounded one is a plugin able to push every row under it off the bottom
 * with one long string. Six covers the whole of TORIRS_CHROME_INPUT_MAX in
 * the 320-logical pane this presents into -- 292 pixels of content column is
 * about 55 characters a line -- so nothing a plugin can say today reaches it.
 * A narrower pane would, and cutting at six is then the ceiling doing its
 * job; the one line every label used to get cut nearly everything.
 */
#define DBG_LABEL_LINES_MAX 6
/**
 * Edge of the arrow button on a closed dropdown, and the width of a scrollbar.
 *
 * One number because in the reference it is one sprite: the same 16x16 arrow
 * (graphic_788 down, graphic_773 up) sits on the left of every closed dropdown
 * and at both ends of every scrollbar, and ~script31 builds the bar 16 wide to
 * hold it. Scaled here, so a 3x chrome gets a 48px bar with the arrow blown up
 * to fill it rather than a 16px sprite marooned in a 48px column.
 */
/* A round theme's bar is a slim grip and nothing else. */
#define DBG_SCROLL_W DBG_PX(ui->theme.corner > 0 ? 10 : TORIRS_CHROME_M_SCROLL_W)
/**
 * The arrow on a closed dropdown is sized to its ROW, not to the scrollbar.
 *
 * It used to be DBG_SCROLL_W, on the strength of it being the same sprite --
 * but the sprite is stretched into whatever box it is given, and a 16-wide
 * arrow inside an 18-tall field box leaves one pixel of frame above and below
 * it. Sized from the row it lives in, it sits inside the box's inset the way
 * script_3850 places it.
 */
#define DBG_DROP_ARROW_W DBG_PX(TORIRS_CHROME_M_DROP_ARROW)
/** The scrollbar grip's two fixed caps (~script31: `cc_setsize(0, 5, 1, 0)`). */
#define DBG_SCROLL_CAP_H DBG_PX(TORIRS_CHROME_M_SCROLL_CAP_H)
/** Shortest the grip may get, caps included (~script31: `if ($height9 < 10)`). */
#define DBG_SCROLL_GRIP_MIN DBG_PX(TORIRS_CHROME_M_SCROLL_GRIP_MIN)
/** Air around the open list's rows (script_9114 sizes it `$int26 + 4`). */
#define DBG_DROP_LIST_PAD DBG_PX(TORIRS_CHROME_M_DROP_LIST_PAD)
/** Row pitch inside the open dropdown list.
 *
 *  The reference's rows are 20 tall around a 14px line. Written as the line
 *  box plus its air rather than as 20 so a re-bake reflows the list instead of
 *  cropping it, which is the same rule every other metric here follows -- the
 *  authored TORIRS_CHROME_M_DROP_LIST_ROW_H is what this comes out at for the
 *  p12 the rows are set in, and is there for the presentations that cannot
 *  measure a face at all. */
#define DBG_DROP_ROW_H (ToriRSChrome_FontLineBoxQ(ui->theme.font_row, ui->scale_q) + DBG_PX(4))
/* A separator is an ordinary row with a rule down its middle, so it needs no
 * height of its own -- see the SEPARATOR case in dbg_build_window. */

/* ---- colour picker -------------------------------------------------------
 *
 * The swatch is INSIDE the field box, at its left, so a colour row is the same
 * control as a text row with a sample in front of it -- the reference's own
 * settings fields all wear one box, and giving the colour rows a second one
 * beside it would make the column ragged for the sake of one widget kind.
 */
/** Side of the swatch square inside the field box. */
#define DBG_SWATCH DBG_PX(TORIRS_CHROME_M_SWATCH)
/** Air between the swatch and the hex it labels. */
#define DBG_SWATCH_GAP DBG_PX(TORIRS_CHROME_M_SWATCH_GAP)
/** Height of one axis bar in the popup. */
#define DBG_COLORBAR_H DBG_PX(TORIRS_CHROME_M_COLORBAR_H)
/** Air above, below and between the bars. */
#define DBG_COLORBAR_GAP DBG_PX(TORIRS_CHROME_M_COLORBAR_GAP)
/** Width of the marker drawn over the chosen cell of a bar. */
#define DBG_COLORBAR_MARK DBG_PX(3)
/** The popup's own padding, matching the dropdown list's. */
#define DBG_COLORPOP_PAD DBG_DROP_LIST_PAD
/** Popup width. Wide enough that the 128-step lightness bar gets more than one
 *  pixel per value at 1x, which is what makes a sweep along it read as
 *  continuous rather than notched. */
#define DBG_COLORPOP_W DBG_PX(160)
/** Air either side of a button's caption, when one is measured rather than
 *  centred in the label column (the open dropdown list's rows). */
#define DBG_BUTTON_PAD_X DBG_PX(8)
/** Air around a tab's caption. The vertical pad is the tab's whole height over
 *  the line box; there is no bottom border on the selected tab, which is what
 *  joins it to the content below (see dbg_push_tabstrip). */
#define DBG_TAB_PAD_X DBG_PX(TORIRS_CHROME_M_TAB_PAD_X)
/** A tab's own height, so a strip is the same 20 everywhere rather than
 *  whatever the row face happens to measure. */
#define DBG_TAB_H DBG_PX(TORIRS_CHROME_M_TAB_H)
/** Thickness of the optional nine-slice panel frame's RAIL -- what the content
 *  column is inset by. See dbg_push_frame; the corners are wider. */
#define DBG_FRAME DBG_PX(TORIRS_CHROME_M_FRAME)
/** Side of one frame corner tile. It carries this much rail along each of its
 *  two outer edges, so it is blitted square rather than at the rail's width. */
#define DBG_FRAME_CORNER DBG_PX(TORIRS_CHROME_M_FRAME_CORNER)
/** Air between the close button and the panel's inner edge. */
#define DBG_CLOSE_PAD DBG_PX(TORIRS_CHROME_M_CLOSE_PAD)
/** Narrowest a compressed tab may get before its caption is simply clipped. */
#define DBG_TAB_MIN_W DBG_PX(12)
/** Narrowest a panel may be, before borders. */
#define DBG_MIN_CONTENT_W DBG_PX(16)
/** Edge of one dot in a resize grip's caret. */
#define DBG_GRIP_DOT DBG_PX(2)
/** Centre-to-centre step between grip dots, along both axes. */
#define DBG_GRIP_PITCH DBG_PX(3)
/** Carets in a grip: three nested chevrons, the shortest in the corner. A
 *  COUNT, not a length -- a 2x grip is the same three chevrons drawn twice the
 *  size, not six of them. */
#define DBG_GRIP_LINES 3
/** The grip's drawn extent, both axes. */
#define DBG_GRIP_SIZE ((DBG_GRIP_LINES - 1) * DBG_GRIP_PITCH + DBG_GRIP_DOT)
/** The grip's grab box: the drawn triangle plus a pixel of slop each way. */
#define DBG_GRIP_HIT (DBG_GRIP_SIZE + DBG_PX(2))
/** Narrowest a panel may be dragged. Below this the grip and the title bar
 *  would be fighting over the same pixels. */
#define DBG_MIN_PANEL_W (DBG_GRIP_HIT + 2 * DBG_PAD_X + DBG_PX(2))
/** Shortest a panel may be dragged: its header block, a pad, and the strip the
 *  grip lives in. Anything less is a panel with no room to grab. */
#define DBG_MIN_PANEL_H                                                                            \
    (ToriRSChrome_FontLineBoxQ(ui->theme.font_title, ui->scale_q) + DBG_PX(3) + DBG_PAD_Y +       \
     DBG_GRIP_HIT + DBG_RULE)

struct ToriRSChromeTheme const torirs_chrome_theme_default = {
    .panel_body = 0x232323,
    .panel_border = 0x6E6E60,
    .panel_title_bg = 0x000000,
    .panel_title_text = 0xC8C8C8,
    .text = 0xDCDCDC,
    .text_dim = 0x8C8C8C,
    .accent = 0xFFFF00,
    .input_bg = 0x101010,
    .input_border = 0x5A5A50,
    .input_border_focus = 0xFFFF00,
    .input_text = 0xFFFFFF,
    /* A shade off the flat panel body, for the same reason the osrs theme's is
     * a shade off the brown: a multiline box at input_bg reads as a hole. */
    .textarea_bg = 0x1A1A1A,
    .check_box = 0x9A9A8C,
    .check_mark = 0x50FF50,
    /* The minimenu's own palette (UITREE_MINIMENU_COLOR_BODY and the black
     * chrome strips emit_minimenu draws), so a debug menu and a game minimenu
     * on screen together read as the same widget. */
    .menu_body = 0x5D5447,
    .menu_chrome = 0x000000,
    .menu_text = 0xFFFFFF,
    .menu_hover_text = 0xFFFF00,
    .separator = 0x4B4B4B,
    /* The flat look keeps the dropdown's *structure* -- inset button, veiled
     * rows, a veil under the cursor -- and only drops the reference palette
     * for its own grey one. The bands are near-invisible (250/255) so the
     * zebra reads as a hairline rather than as stripes on a grey panel, and
     * the hover veil is the one that has to be obvious. */
    .dropdown_border = 0x1A1A1A,
    .dropdown_border_inner = 0x5A5A50,
    .dropdown_text = 0xDCDCDC,
    .dropdown_veil = 0x000000,
    .dropdown_band_trans = 250,
    .dropdown_band_trans_alt = 255,
    .dropdown_row_trans_hover = 150,
    .dropdown_hover_trans = 220,
    .scroll_track = 0x23201B,
    .scroll_grip = 0x4D4233,
    .scroll_grip_hi = 0x766654,
    .scroll_grip_lo = 0x332D25,
    .text_shadowed = 0,
    .font_row = TORIRS_CHROME_FONT_SMALL,
    .skin_panel_body = 0,
    .skin_dropdown = 0,
    /* The roles' faces and colours as they were written at each draw site
     * before they were keys (2026-11-09): the Menu face for titles, menus and
     * source, the Small face for keycaps and tooltips, and the accent, the
     * hint yellow or another key of this theme wherever a role borrowed one.
     * Each value below is the one named beside it, so nothing moved. */
    .font_title = TORIRS_CHROME_FONT_MENU,
    .font_menu = TORIRS_CHROME_FONT_MENU,
    .font_small = TORIRS_CHROME_FONT_SMALL,
    .font_code = TORIRS_CHROME_FONT_MENU,
    .font_icon = 0,
    .row_h_base = 0,
    .menu_text_shadowed = 1,
    .flat_controls = 0,
    .text_hover = 0xFFFF00,          /* accent */
    .outline_hover = 0xFFFF00,       /* accent */
    .selection_bg = 0xFFFF00,        /* accent */
    .selection_trans = 160,
    .selection_text = 0xDCDCDC,      /* text */
    .row_hover = 0x000000,           /* dropdown_veil */
    .row_hover_trans = 150,          /* dropdown_row_trans_hover */
    .text_selection = 0xFFFF00,      /* input_border_focus */
    .text_selection_trans = 150,
    .keycap_bg = 0x101010,           /* input_bg */
    .keycap_border = 0x5A5A50,       /* dropdown_border_inner */
    .keycap_text = 0xFFFF00,         /* menu_hover_text */
    .tooltip_bg = 0x5D5447,          /* menu_body */
    .tooltip_border = 0x000000,      /* menu_chrome */
    .tooltip_text = 0xFFFF00,        /* menu_hover_text */
    .menu_title_text = 0x5D5447,     /* menu_body */
    .tab_marker = 0xFFFF00,          /* accent */
    .slider_knob = 0x4D4233,         /* scroll_grip */
    .slider_knob_hover = 0xFFFF00,   /* accent */
    .progress_fill = 0x50FF50,       /* check_mark */
    .grip = 0x6E6E60,                /* panel_border */
    .error = 0xFF5555,
};

/*
 * The reference interface palette.
 *
 * Note what this is NOT: an invented brown. Every constant below already
 * appears in the client -- 0x5D5447 is UITREE_MINIMENU_COLOR_BODY, and the
 * black chrome and 0xFFFF00 hover are what emit_minimenu draws. Picking them
 * from what the game draws rather than from a screenshot is what keeps a panel
 * and a real widget agreeing when they sit next to each other.
 */
struct ToriRSChromeTheme const torirs_chrome_theme_osrs = {
    .panel_body = TORIRS_CHROME_C_BODY,
    /* Black, like every menu and interface edge the game draws. */
    .panel_border = TORIRS_CHROME_C_CHROME,
    .panel_title_bg = TORIRS_CHROME_C_CHROME,
    /* The minimenu's own title colour -- the body brown on the black bar, which
     * is exactly what emit_minimenu draws "Choose Option" in. It used to be the
     * interfaces' heading orange, and a panel titled in orange next to a
     * minimenu titled in brown read as two different widgets. */
    .panel_title_text = TORIRS_CHROME_C_BODY,
    .text = TORIRS_CHROME_C_TEXT,
    /* script_3850 sets an ENABLED setting's label in 0xff981f and a disabled
     * one in 0x9f9f9f -- so the settings page's row labels are orange, not the
     * grey this used. That one colour is most of why a panel here and the real
     * settings page side by side did not read as the same interface. */
    .text_dim = TORIRS_CHROME_C_LABEL,
    .accent = TORIRS_CHROME_C_ACCENT,
    /* Text entry is black-on-black-bordered in the reference, not inset grey. */
    .input_bg = TORIRS_CHROME_C_FIELD_BG,
    .input_border = 0x3E3529,
    .input_border_focus = TORIRS_CHROME_C_ACCENT,
    .input_text = TORIRS_CHROME_C_TEXT,
    /* ~script7210's own fill for the ground-items lists. */
    .textarea_bg = TORIRS_CHROME_C_TEXTAREA_BG,
    .check_box = TORIRS_CHROME_C_CHROME,
    /* The green/red pair the interfaces use for on/off state. */
    .check_mark = TORIRS_CHROME_C_ON,
    .menu_body = TORIRS_CHROME_C_BODY,
    .menu_chrome = TORIRS_CHROME_C_CHROME,
    .menu_text = TORIRS_CHROME_C_TEXT,
    .menu_hover_text = TORIRS_CHROME_C_ACCENT,
    .separator = TORIRS_CHROME_C_CHROME,
    /* script_3850, verbatim: the closed button is graphic_297 tiled, framed in
     * 0x0e0e0c with a 0x474745 inset, its value set in 0xff981f. */
    .dropdown_border = TORIRS_CHROME_C_FRAME,
    .dropdown_border_inner = TORIRS_CHROME_C_FRAME_INSET,
    .dropdown_text = TORIRS_CHROME_C_LABEL,
    /* script_9114, verbatim: black bands at 220 and 200, 240 under the
     * cursor. The hovered row is the LEAST veiled one, so the highlight is
     * the tiled body showing through rather than a colour painted on. */
    .dropdown_veil = TORIRS_CHROME_C_CHROME,
    .dropdown_band_trans = 220,
    .dropdown_band_trans_alt = 200,
    .dropdown_row_trans_hover = 240,
    .dropdown_hover_trans = 220,
    .scroll_track = TORIRS_CHROME_C_SCROLL_TRACK,
    .scroll_grip = TORIRS_CHROME_C_SCROLL_GRIP,
    .scroll_grip_hi = TORIRS_CHROME_C_SCROLL_GRIP_HI,
    .scroll_grip_lo = TORIRS_CHROME_C_SCROLL_GRIP_LO,
    .text_shadowed = 1,
    /* p12: the face the reference sets interface body text in. Rows grow from
     * the 12px debug box to the game's 16px one, which is the point -- this
     * chrome is meant to sit beside real widgets, not below them. */
    .font_row = TORIRS_CHROME_FONT_BODY,
    .skin_panel_body = 1,
    .skin_dropdown = 1,
    /* As in the flat theme above: each role's face and colour is the one its
     * draw site read before the role was a key. */
    .font_title = TORIRS_CHROME_FONT_MENU,
    .font_menu = TORIRS_CHROME_FONT_MENU,
    .font_small = TORIRS_CHROME_FONT_SMALL,
    .font_code = TORIRS_CHROME_FONT_MENU,
    .font_icon = 0,
    .row_h_base = 0,
    .menu_text_shadowed = 1,
    .flat_controls = 0,
    .text_hover = TORIRS_CHROME_C_ACCENT,
    .outline_hover = TORIRS_CHROME_C_ACCENT,
    .selection_bg = TORIRS_CHROME_C_ACCENT,
    .selection_trans = 160,
    .selection_text = TORIRS_CHROME_C_TEXT,
    .row_hover = TORIRS_CHROME_C_CHROME,        /* dropdown_veil */
    .row_hover_trans = 240,                     /* dropdown_row_trans_hover */
    .text_selection = TORIRS_CHROME_C_ACCENT,   /* input_border_focus */
    .text_selection_trans = 150,
    .keycap_bg = TORIRS_CHROME_C_FIELD_BG,      /* input_bg */
    .keycap_border = TORIRS_CHROME_C_FRAME_INSET, /* dropdown_border_inner */
    .keycap_text = TORIRS_CHROME_C_ACCENT,      /* menu_hover_text */
    .tooltip_bg = TORIRS_CHROME_C_BODY,         /* menu_body */
    .tooltip_border = TORIRS_CHROME_C_CHROME,   /* menu_chrome */
    .tooltip_text = TORIRS_CHROME_C_ACCENT,     /* menu_hover_text */
    .menu_title_text = TORIRS_CHROME_C_BODY,    /* menu_body */
    .tab_marker = TORIRS_CHROME_C_ACCENT,
    .slider_knob = TORIRS_CHROME_C_SCROLL_GRIP, /* scroll_grip */
    .slider_knob_hover = TORIRS_CHROME_C_ACCENT,
    .progress_fill = TORIRS_CHROME_C_ON,        /* check_mark */
    .grip = TORIRS_CHROME_C_CHROME,             /* panel_border */
    .error = 0xFF5555,
};

/*
 * The map editor's look. See the declaration for what it is; the values are
 * VS Code's "Dark+" where that theme has a word for the role, and chosen
 * beside it where it does not. tools/chrome_ui_theme_preview.py reads this
 * initialiser (one `.key = value,` a line) to draw its picture and to print
 * each pair's contrast, so keep it one key a line.
 *
 * What each neutral is for, darkest first:
 *   0x1E1E1E  wells: a text field, a list, a code view, a preview
 *   0x1F1F1F  what floats: an open list, a menu
 *   0x252526  a panel's body
 *   0x2D2D2D  a title bar; a scrollbar's track
 *   0x3C3C3C  hairlines; the menu bar and the status bar
 * A field is a well with a hairline a pixel inside its box (`dropdown_border`
 * is the body's colour, so the outer line is not seen), which is where the
 * focus ring is drawn: a focused field swaps its hairline for the accent
 * rather than gaining a second line.
 */
struct ToriRSChromeTheme const torirs_chrome_theme_editor = {
    .panel_body = 0x252526,
    .panel_border = 0x3C3C3C,
    .panel_title_bg = 0x2D2D2D,
    .panel_title_text = 0xCCCCCC,
    .text = 0xCCCCCC,
    .text_dim = 0x9D9D9D,
    .accent = 0x3794FF,
    .input_bg = 0x1E1E1E,
    .input_border = 0x3C3C3C,
    .input_border_focus = 0x3794FF,
    .input_text = 0xCCCCCC,
    .textarea_bg = 0x1E1E1E,
    .check_box = 0x7A7A7A,
    .check_mark = 0xFFFFFF,
    .menu_body = 0x1F1F1F,
    .menu_chrome = 0x3C3C3C,
    .menu_text = 0xCCCCCC,
    .menu_hover_text = 0xFFFFFF,
    .separator = 0x3C3C3C,
    .dropdown_border = 0x252526,
    .dropdown_border_inner = 0x3C3C3C,
    .dropdown_text = 0xCCCCCC,
    .dropdown_veil = 0x000000,
    .dropdown_band_trans = 255,
    .dropdown_band_trans_alt = 255,
    .dropdown_row_trans_hover = 255,
    .dropdown_hover_trans = 255,
    .scroll_track = 0x2D2D2D,
    .scroll_grip = 0x4F4F4F,
    .scroll_grip_hi = 0x4F4F4F,
    .scroll_grip_lo = 0x4F4F4F,
    .text_shadowed = 0,
    .font_row = TORIRS_CHROME_FONT_UI,
    .row_h = 0,
    .skin_panel_body = 0,
    .skin_dropdown = 0,
    .font_title = TORIRS_CHROME_FONT_UI_BOLD,
    .font_menu = TORIRS_CHROME_FONT_UI,
    .font_small = TORIRS_CHROME_FONT_UI_SMALL,
    .font_code = TORIRS_CHROME_FONT_UI_MONO,
    .font_icon = TORIRS_CHROME_FONT_ICON,
    .row_h_base = 22,
    .menu_text_shadowed = 0,
    .flat_controls = 1,
    .text_hover = 0xFFFFFF,
    .outline_hover = 0x3794FF,
    .button_bg = 0x3A3D41,
    .button_bg_hover = 0x45494E,
    .button_bg_checked = 0x094771,
    .button_border = 0x3A3D41,
    .selection_bg = 0x094771,
    .selection_trans = 0,
    .selection_text = 0xFFFFFF,
    .row_hover = 0x2A2D2E,
    .row_hover_trans = 0,
    .text_selection = 0x264F78,
    .text_selection_trans = 0,
    .keycap_bg = 0x2B2D30,
    .keycap_border = 0x2B2D30,
    .keycap_text = 0x9D9D9D,
    .tooltip_bg = 0x2D2D30,
    .tooltip_border = 0x454545,
    .tooltip_text = 0xCCCCCC,
    .menu_title_text = 0xCCCCCC,
    .tab_marker = 0x3794FF,
    .slider_knob = 0xCCCCCC,
    .slider_knob_hover = 0xFFFFFF,
    .progress_fill = 0x3794FF,
    .grip = 0x6B6B6B,
    .error = 0xF48771,
};

struct ToriRSChromeTheme const torirs_chrome_theme_graphite = {
    .panel_body = 0x17191B,
    .panel_border = 0x17191B,
    .panel_title_bg = 0x17191B,
    .panel_title_text = 0xEEF1F2,
    .text = 0xEEF1F2,
    .text_dim = 0xA3ABB0,
    .accent = 0xA8D4F5,
    .input_bg = 0x24282B,
    .input_border = 0x24282B,
    .input_border_focus = 0xA8D4F5,
    .input_text = 0xEEF1F2,
    .textarea_bg = 0x24282B,
    .check_box = 0x6E787E,
    .check_mark = 0x0F1A22,
    .menu_body = 0x24282B,
    .menu_chrome = 0x2B3033,
    .menu_text = 0xEEF1F2,
    .menu_hover_text = 0xFFFFFF,
    .separator = 0x2B3033,
    .dropdown_border = 0x24282B,
    .dropdown_border_inner = 0x24282B,
    .dropdown_text = 0xEEF1F2,
    .dropdown_veil = 0x000000,
    .dropdown_band_trans = 255,
    .dropdown_band_trans_alt = 255,
    .dropdown_row_trans_hover = 255,
    .dropdown_hover_trans = 255,
    .scroll_track = 0x17191B,
    .scroll_grip = 0x454C51,
    .scroll_grip_hi = 0x454C51,
    .scroll_grip_lo = 0x454C51,
    .text_shadowed = 0,
    .font_row = TORIRS_CHROME_FONT_UI,
    .row_h = 0,
    .skin_panel_body = 0,
    .skin_dropdown = 0,
    .font_title = TORIRS_CHROME_FONT_UI_BOLD,
    .font_menu = TORIRS_CHROME_FONT_UI,
    .font_small = TORIRS_CHROME_FONT_UI_SMALL,
    .font_code = TORIRS_CHROME_FONT_UI_MONO,
    .font_icon = TORIRS_CHROME_FONT_ICON,
    .row_h_base = 28,
    .menu_text_shadowed = 0,
    .flat_controls = 1,
    .dropdown_label_above = 1,
    .corner = 7,
    .switches = 1,
    .text_hover = 0xFFFFFF,
    .outline_hover = 0xA3ABB0,
    .button_bg = 0x2A2E31,
    .button_bg_hover = 0x363B40,
    .button_bg_checked = 0x454C51,
    .button_border = 0x2A2E31,
    .selection_bg = 0xA8D4F5,
    .selection_trans = 0,
    .selection_text = 0x0F1A22,
    .row_hover = 0x24282B,
    .row_hover_trans = 0,
    .text_selection = 0x3C5B72,
    .text_selection_trans = 0,
    .keycap_bg = 0x2A2E31,
    .keycap_border = 0x2A2E31,
    .keycap_text = 0xA3ABB0,
    .tooltip_bg = 0x2A2E31,
    .tooltip_border = 0x363B40,
    .tooltip_text = 0xEEF1F2,
    .menu_title_text = 0xEEF1F2,
    .tab_marker = 0xA8D4F5,
    .slider_knob = 0xEEF1F2,
    .slider_knob_hover = 0xFFFFFF,
    .progress_fill = 0xA8D4F5,
    .grip = 0x454C51,
    .error = 0xFF8A66,
};

/*
 * The minimenu's geometry, recomputed here rather than included.
 *
 * This is UIMinimenu_LayoutFromLineBox (src/ui/uitree_minimenu.c) verbatim.
 * It is duplicated because including uitree_minimenu.h would drag uitree.h and
 * the whole ui/ layer into a module whose entire point is that it has no
 * dependencies. The duplication is pinned by a test that asserts the two agree
 * for every line box (uitree_test_debug_overlay.c), so it cannot drift
 * silently — if that test fails, this block is the one that is wrong.
 */
struct DbgMenuLayout
{
    int line_height;
    int row_stride;
    int header_bar_h;
    int separator_y;
    int option_base_y;
    int chrome_h;
    int hover_above;
    int hover_below;
    int width_pad;
    int border_inset;
};

static struct DbgMenuLayout
dbg_menu_layout(int line_box, int q)
{
    int const box =
        line_box > 0 ? line_box : ToriRSChrome_ScalePx(q, ToriRSChromeFont_Menu_LINE_BOX);
    struct DbgMenuLayout l;
    /* `box` arrives already scaled (it is a scaled font's line box); the
     * constants around it are chrome pixels and are converted here, each on
     * its own, so at an integer scale the whole layout is the 1x layout
     * multiplied. At scale 1 this is UIMinimenu_LayoutFromLineBox verbatim,
     * which is what the pin test in uitree_test_debug_overlay.c compares
     * against. */
    l.line_height = box - ToriRSChrome_ScalePx(q, 2);
    l.row_stride = box - ToriRSChrome_ScalePx(q, 1);
    l.header_bar_h = box;
    l.separator_y = box + ToriRSChrome_ScalePx(q, 2);
    l.option_base_y = 2 * box - ToriRSChrome_ScalePx(q, 1);
    l.chrome_h = box + ToriRSChrome_ScalePx(q, 5);
    l.hover_above = box - ToriRSChrome_ScalePx(q, 3);
    l.hover_below = ToriRSChrome_ScalePx(q, 3);
    l.width_pad = ToriRSChrome_ScalePx(q, 8);
    l.border_inset = box + ToriRSChrome_ScalePx(q, 3);
    return l;
}

/* ---- HSL16 colour --------------------------------------------------------
 *
 * The revision's own palette, recomputed here rather than read out of the
 * rasteriser's g_hsl16_to_pixel_table.
 *
 * This module links no renderer (see the header's dependency note), and that
 * is not an obstacle to route around -- it is what makes a swatch drawable in
 * a test with no scene, in a build whose palette has not been initialised, and
 * on the frame before any cache has opened. So the arithmetic is ported
 * instead: pix3d_init_palette at brightness 0.8, constant for constant, with
 * the one pow() it needs replaced by the ramp below.
 *
 * A SECOND IMPLEMENTATION OF A CONVERSION IS A LIABILITY unless something
 * checks it, so something does: test-debug-overlay-visual links both this and
 * toridraw and asserts they agree on all 32768 entries. That test is also what
 * will say so if the client ever changes its palette brightness -- the failure
 * names the drift instead of leaving the chrome a shade off for a year.
 */

/** pow(i / 256.0, 0.8) * 256, truncated -- pix3d_set_gamma's per-channel step
 *  at the brightness the client builds its palette with. Baked because the
 *  alternative is <math.h> and a libm link in a module that has neither. */
static const short DBG_HSL_GAMMA80[256] = {
      0,  3,  5,  7,  9, 10, 12, 14, 15, 17, 19, 20, 22, 23, 25, 26,
     27, 29, 30, 31, 33, 34, 35, 37, 38, 39, 41, 42, 43, 44, 46, 47,
     48, 49, 50, 52, 53, 54, 55, 56, 57, 59, 60, 61, 62, 63, 64, 65,
     67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 78, 79, 80, 81, 82, 83,
     84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99,
    100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,
    116,117,118,119,120,121,122,123,124,125,126,127,128,129,130,131,
    132,133,134,134,135,136,137,138,139,140,141,142,143,144,145,146,
    147,147,148,149,150,151,152,153,154,155,156,157,157,158,159,160,
    161,162,163,164,165,166,166,167,168,169,170,171,172,173,174,174,
    175,176,177,178,179,180,181,181,182,183,184,185,186,187,187,188,
    189,190,191,192,193,193,194,195,196,197,198,199,199,200,201,202,
    203,204,205,205,206,207,208,209,210,210,211,212,213,214,215,215,
    216,217,218,219,220,220,221,222,223,224,225,225,226,227,228,229,
    230,230,231,232,233,234,234,235,236,237,238,239,239,240,241,242,
    243,243,244,245,246,247,247,248,249,250,251,251,252,253,254,255,
};

/** One channel of the HSL -> RGB sector walk the reference spells three times
 *  over, once per channel, with a rotated hue. */
static double
dbg_hsl_channel(double t, double p, double q)
{
    if( t > 1.0 )
        t -= 1.0;
    if( t < 0.0 )
        t += 1.0;
    if( t * 6.0 < 1.0 )
        return p + (q - p) * 6.0 * t;
    if( t * 2.0 < 1.0 )
        return q;
    if( t * 3.0 < 2.0 )
        return p + (q - p) * (0.6666666666666666 - t) * 6.0;
    return p;
}

static int
dbg_gamma80(double channel)
{
    int i = (int)(channel * 256.0);
    if( i < 0 )
        i = 0;
    if( i > 255 )
        i = 255;
    return DBG_HSL_GAMMA80[i];
}

uint32_t
ToriRSChrome_Hsl16ToRgb(int hsl16)
{
    /* The palette is indexed exactly as pix3d_init_palette fills it: the outer
     * loop's `y` is the top nine bits (hue and saturation together) and the
     * inner loop's `x` is the seven lightness bits. */
    int const packed = hsl16 & 0xFFFF;
    int const y = packed >> 7;
    double const hue = (double)(y / 8) / 64.0 + 0.0078125;
    double const saturation = (double)(y & 0x7) / 8.0 + 0.0625;
    double const lightness = (double)(packed & 0x7F) / 128.0;
    double r = lightness;
    double g = lightness;
    double b = lightness;

    /* `saturation` is never 0 here -- the +0.0625 floor sees to that -- but the
     * branch is the reference's and is kept so the two read as the same
     * function rather than as one that happens to agree. */
    if( saturation != 0.0 )
    {
        double const q = lightness < 0.5 ? lightness * (saturation + 1.0)
                                         : lightness + saturation - lightness * saturation;
        double const p = lightness * 2.0 - q;
        r = dbg_hsl_channel(hue + 0.3333333333333333, p, q);
        g = dbg_hsl_channel(hue, p, q);
        b = dbg_hsl_channel(hue - 0.3333333333333333, p, q);
    }

    return ((uint32_t)dbg_gamma80(r) << 16) | ((uint32_t)dbg_gamma80(g) << 8) |
           (uint32_t)dbg_gamma80(b);
}

void
ToriRSChrome_Hsl16Split(int hsl16, int* hue, int* sat, int* lum)
{
    int const packed = hsl16 & 0xFFFF;
    if( hue )
        *hue = (packed >> 10) & 0x3F;
    if( sat )
        *sat = (packed >> 7) & 0x7;
    if( lum )
        *lum = packed & 0x7F;
}

int
ToriRSChrome_Hsl16Pack(int hue, int sat, int lum)
{
    if( hue < 0 )
        hue = 0;
    if( hue > TORIRS_CHROME_COLOR_HUE_STEPS - 1 )
        hue = TORIRS_CHROME_COLOR_HUE_STEPS - 1;
    if( sat < 0 )
        sat = 0;
    if( sat > TORIRS_CHROME_COLOR_SAT_STEPS - 1 )
        sat = TORIRS_CHROME_COLOR_SAT_STEPS - 1;
    if( lum < 0 )
        lum = 0;
    if( lum > TORIRS_CHROME_COLOR_LUM_STEPS - 1 )
        lum = TORIRS_CHROME_COLOR_LUM_STEPS - 1;
    return (hue << 10) | (sat << 7) | lum;
}

/** ceil() for a non-negative double, so this file needs no <math.h>. */
static int
dbg_ceil_nonneg(double v)
{
    int const truncated = (int)v;
    return (double)truncated < v ? truncated + 1 : truncated;
}

int
ToriRSChrome_Hsl16FromRgb(uint32_t rgb)
{
    /*
     * A port of the reference's rgbToHSL at brightness 1.0, which is what makes
     * its pow(channel, 1/brightness) an identity and lets the gamma step drop
     * out. Written out rather than approximated because the QUANTISATION is the
     * point: the ceilings and the `% 63` are what land a chosen colour on the
     * same palette entry the game's own art uses, and a "close enough"
     * conversion gives a beam that is visibly the wrong hue.
     *
     * The same conversion the plugin api exposes as hsl_from_rgb, and now the
     * only copy of it -- app_plugin_hsl_from_rgb calls through to here.
     */
    double const r = (double)((rgb >> 16) & 0xFF) / 255.0;
    double const g = (double)((rgb >> 8) & 0xFF) / 255.0;
    double const b = (double)(rgb & 0xFF) / 255.0;
    double max = r > g ? r : g;
    double min = r < g ? r : g;
    double hue = 0.0;
    double span;
    double sat;
    double lum;

    if( b > max )
        max = b;
    if( b < min )
        min = b;
    span = max - min;

    /* Hue as Color.RGBtoHSB computes it: 0 on a grey, where the sector is
     * undefined rather than zero by accident. */
    if( span > 0.0 )
    {
        double const rc = (max - r) / span;
        double const gc = (max - g) / span;
        double const bc = (max - b) / span;
        if( r >= max )
            hue = bc - gc;
        else if( g >= max )
            hue = 2.0 + rc - bc;
        else
            hue = 4.0 + gc - rc;
        hue /= 6.0;
        if( hue < 0.0 )
            hue += 1.0;
    }

    /* HSB -> HSL. `max` is the brightness and `span / max` the HSB saturation;
     * the reference recovers luminance from them and re-derives an HSL
     * saturation against it. */
    {
        double const brightness = max;
        double const hsb_sat = max > 0.0 ? span / max : 0.0;
        double const other = 1.0 - (brightness - (brightness * hsb_sat) / 2.0);
        lum = brightness - (brightness * hsb_sat) / 2.0;
        sat = (lum > 0.0 && lum < 1.0) ? (brightness - lum) / (lum < other ? lum : other) : 0.0;
    }

    {
        int h = dbg_ceil_nonneg(hue * 64.0) % 63;
        int const s = dbg_ceil_nonneg(sat * 7.0);
        int const l = dbg_ceil_nonneg(lum * 127.0);
        if( h < 0 )
            h = 0;
        return ToriRSChrome_Hsl16Pack(h, s, l);
    }
}

int
ToriRSChrome_Hsl16NearestRgb(uint32_t rgb)
{
    int const want_r = (int)((rgb >> 16) & 0xFF);
    int const want_g = (int)((rgb >> 8) & 0xFF);
    int const want_b = (int)(rgb & 0xFF);
    int best = 0;
    long best_d = -1;

    /*
     * The whole palette, in sum-of-squares. Exact rather than clever, because
     * the axes are not independent under the palette's own gamma and a
     * per-axis guess lands a shade off in exactly the cases a picker is used
     * for -- and because "closest" is the only definition of this that keeps
     * the round trip still.
     *
     * The scan runs over all 65536 packed values rather than the 32768
     * distinct ones, since hue and saturation share the top nine bits and the
     * duplicates cost nothing but iterations. First match wins, so a colour
     * with several exact representatives always resolves to the same one --
     * which is the other half of stability.
     */
    for( int hsl = 0; hsl < 65536; hsl++ )
    {
        uint32_t const c = ToriRSChrome_Hsl16ToRgb(hsl);
        long const dr = (long)((c >> 16) & 0xFF) - want_r;
        long const dg = (long)((c >> 8) & 0xFF) - want_g;
        long const db = (long)(c & 0xFF) - want_b;
        long const d = dr * dr + dg * dg + db * db;
        if( best_d >= 0 && d >= best_d )
            continue;
        best_d = d;
        best = hsl;
        if( d == 0 )
            break;
    }
    return best;
}

static int
dbg_hex_digit(char c)
{
    if( c >= '0' && c <= '9' )
        return c - '0';
    if( c >= 'a' && c <= 'f' )
        return c - 'a' + 10;
    if( c >= 'A' && c <= 'F' )
        return c - 'A' + 10;
    return -1;
}

int
ToriRSChrome_ParseHexRgb(char const* text, uint32_t* out)
{
    uint32_t value = 0;

    assert(out);
    assert(text);
    while( *text == ' ' || *text == '\t' )
        text++;
    if( *text == '#' )
        text++;
    else if( text[0] == '0' && (text[1] == 'x' || text[1] == 'X') )
        text += 2;

    for( int i = 0; i < 6; i++ )
    {
        int const digit = dbg_hex_digit(text[i]);
        if( digit < 0 )
            return 0;
        value = (value << 4) | (uint32_t)digit;
    }
    /* Exactly six digits: a seventh means the user typed something this is not,
     * and truncating it would commit a colour they did not write. */
    if( dbg_hex_digit(text[6]) >= 0 )
        return 0;

    *out = value;
    return 1;
}

/* ---- scale ---------------------------------------------------------------- */

int
ToriRSChrome_ScalePx(int q, int px)
{
    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    /* Halves away from zero, so a negative offset converts to the mirror of
     * the positive one and a box drawn from either end lands on one grid. */
    if( px < 0 )
        return -((-px * q + TORIRS_CHROME_SCALE_Q_ONE / 2) / TORIRS_CHROME_SCALE_Q_ONE);
    return (px * q + TORIRS_CHROME_SCALE_Q_ONE / 2) / TORIRS_CHROME_SCALE_Q_ONE;
}

int
ToriRSChrome_UnscalePx(int q, int device_px)
{
    int c;

    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    if( q % TORIRS_CHROME_SCALE_Q_ONE == 0 )
        return device_px / (q / TORIRS_CHROME_SCALE_Q_ONE);
    /* The cell whose converted span holds the pixel. The estimate is within one
     * of it: ScalePx moves a boundary by at most half a pixel. */
    c = device_px * TORIRS_CHROME_SCALE_Q_ONE / q;
    while( ToriRSChrome_ScalePx(q, c + 1) <= device_px )
        c++;
    while( ToriRSChrome_ScalePx(q, c) > device_px )
        c--;
    return c;
}

int
ToriRSChrome_ScaleTier(int q)
{
    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    return (q + TORIRS_CHROME_SCALE_Q_ONE - 1) / TORIRS_CHROME_SCALE_Q_ONE;
}

/* ---- text metrics -------------------------------------------------------- */

/*
 * The UI faces: which vendored face each UI slot draws from and how big.
 *
 * `em_px` is the face's em in 1x chrome pixels. `ascent_px` and `line_box_px`
 * are LAYOUT numbers, the two every face here has (the baseline's offset from
 * the top of its line box, and the box): whole pixels at 1x, chosen so the
 * face's descender is inside the box and a capital sits centred in a row that
 * centres the box (dbg_row_text_baseline) -- Inter's capital is 9.5 px tall
 * at 13 px, so ascent 14 in a box of 18 leaves 4.5 px above it and 4 below
 * its baseline. They are not the font's own ascent and descent, which would
 * sit the text high in the row. The icon face's box is its em, the baseline
 * its foot: an icon is centred by centring its line box.
 *
 * UI and UI_BOLD share a line box, as Body and Menu do, so a row that swaps
 * between them reflows nothing.
 *
 * tools/chrome_ui_theme_preview.py reads these rows to draw its picture: one
 * row a line, the slot first.
 */
struct DbgUiFace
{
    unsigned short const* advance_units;
    int units_per_em;
    int em_px;
    int ascent_px;
    int line_box_px;
};

#define DBG_UI_FACE(slot, Face, em, ascent, box)                                                   \
    [(slot) - TORIRS_CHROME_FONT_GAME_COUNT] = {                                                   \
        ToriRSChromeUiFont_##Face##_advance_units, ToriRSChromeUiFont_##Face##_UPEM, em, ascent,   \
        box                                                                                        \
    }

static struct DbgUiFace const
    k_dbg_ui_faces[TORIRS_CHROME_FONT_SLOT_COUNT - TORIRS_CHROME_FONT_GAME_COUNT] = {
        DBG_UI_FACE(TORIRS_CHROME_FONT_UI, InterRegular, 13, 14, 18),
        DBG_UI_FACE(TORIRS_CHROME_FONT_UI_SMALL, InterRegular, 11, 11, 14),
        DBG_UI_FACE(TORIRS_CHROME_FONT_UI_BOLD, InterSemiBold, 13, 14, 18),
        DBG_UI_FACE(TORIRS_CHROME_FONT_UI_MONO, JetBrainsMono, 12, 13, 17),
        DBG_UI_FACE(TORIRS_CHROME_FONT_ICON, Icons, 16, 16, 16),
    };

#undef DBG_UI_FACE

/** The UI face of `font_slot`, or NULL for a game face (and for a value that
 *  is no slot, which the game tables below read as Small). */
static struct DbgUiFace const*
dbg_ui_face(int font_slot)
{
    if( font_slot < TORIRS_CHROME_FONT_GAME_COUNT || font_slot >= TORIRS_CHROME_FONT_SLOT_COUNT )
        return NULL;
    return &k_dbg_ui_faces[font_slot - TORIRS_CHROME_FONT_GAME_COUNT];
}

int
ToriRSChrome_FontEmPx(int font_slot)
{
    struct DbgUiFace const* face = dbg_ui_face(font_slot);
    return face ? face->em_px : 0;
}

int
ToriRSChrome_FontUnitsPerEm(int font_slot)
{
    struct DbgUiFace const* face = dbg_ui_face(font_slot);
    return face ? face->units_per_em : 0;
}

int
ToriRSChrome_FontDrawsByte(unsigned char c)
{
    /* The printable ASCII: 94 bytes, which is every glyph slot an atlas has. */
    return c >= 0x21 && c <= 0x7E;
}

int
ToriRSChrome_FontAdvanceUnits(int font_slot, unsigned char c)
{
    struct DbgUiFace const* face = dbg_ui_face(font_slot);

    if( !face )
        return 0;
    /* A byte the atlas has no glyph slot for is drawn as the advance-only
     * glyph, which steps the pen by the space's advance; so it measures as
     * one. That covers the control bytes below the table's first, too. */
    if( !ToriRSChrome_FontDrawsByte(c) )
        c = ' ';
    return face->advance_units[c - ToriRSChromeUiFont_FIRST_BYTE];
}

/*
 * The (slot, tier) pair, resolved against the bake.
 *
 * Nine tables, not three multiplied by a factor: an advance is the pen step of
 * a glyph that was BAKED at this size, so reading the 2x table is the only way
 * to measure what the 2x renderer will actually draw. The bake happens to make
 * the two agree exactly (fontbake scales every metric by the same integer),
 * and that is a property worth having rather than one worth assuming -- the
 * scaled-metrics test asserts it.
 */
static int const*
dbg_tier_advance_table(int font_slot, int scale)
{
    assert(scale >= TORIRS_CHROME_SCALE_MIN);
    assert(scale <= TORIRS_CHROME_SCALE_MAX);
    switch( font_slot )
    {
    case TORIRS_CHROME_FONT_MENU:
        return scale == 3   ? ToriRSChromeFont_Menu3x_advance_px
               : scale == 2 ? ToriRSChromeFont_Menu2x_advance_px
                            : ToriRSChromeFont_Menu_advance_px;
    case TORIRS_CHROME_FONT_BODY:
        return scale == 3   ? ToriRSChromeFont_Body3x_advance_px
               : scale == 2 ? ToriRSChromeFont_Body2x_advance_px
                            : ToriRSChromeFont_Body_advance_px;
    default:
        return scale == 3   ? ToriRSChromeFont_Small3x_advance_px
               : scale == 2 ? ToriRSChromeFont_Small2x_advance_px
                            : ToriRSChromeFont_Small_advance_px;
    }
}

/*
 * The advance table at scale `q`: the bake's at a tier, and between tiers each
 * glyph's 1x advance through ToriRSChrome_ScalePx on its own -- rounded per
 * glyph, which is how the glyph atlas for that scale steps its pen
 * (torirs_chrome_bake.c builds its advances with the same call).
 *
 * The fractional tables are made and filled the first time a scale is
 * measured at, and never again: a table is 256 ints, a pure function of
 * (slot, q), and nothing per frame may allocate. Only the (slot, q) pairs a
 * process measures at are made (ToriRSChrome_AdvanceTablesFree ends them).
 * q = 4, 8, 12 never reach the fill at all, so the integer scales read the
 * bake's own numbers.
 */
static int* g_dbg_adv_q[TORIRS_CHROME_FONT_SLOT_COUNT][TORIRS_CHROME_SCALE_Q_MAX + 1];

/* A new, unfilled (slot, q) table; dbg_adv_q_publish names it once filled,
 * so a reader never sees one half written. */
static int*
dbg_adv_q_new(void)
{
    int* table = ToriMem_Alloc(ToriMem_Ui(), 256 * sizeof(int));
    assert(table);
    return table;
}

static int const*
dbg_adv_q_publish(int slot, int q, int* table)
{
    assert(table);
    /* Two measurers filled the same table: both hold the same numbers. */
    if( g_dbg_adv_q[slot][q] )
    {
        ToriMem_Free(ToriMem_Ui(), table);
        return g_dbg_adv_q[slot][q];
    }
    g_dbg_adv_q[slot][q] = table;
    return table;
}

void
ToriRSChrome_AdvanceTablesFree(void)
{
    for( int s = 0; s < TORIRS_CHROME_FONT_SLOT_COUNT; s++ )
        for( int q = 0; q <= TORIRS_CHROME_SCALE_Q_MAX; q++ )
        {
            ToriMem_Free(ToriMem_Ui(), g_dbg_adv_q[s][q]);
            g_dbg_adv_q[s][q] = NULL;
        }
}

/* The UI tables' first entry is the space: a byte with no glyph slot reads it. */
_Static_assert(ToriRSChromeUiFont_FIRST_BYTE == ' ', "the UI advance tables start at the space");

/**
 * A UI face's advance in device pixels at scale `q`, from font units.
 *
 * THE ROUNDING RULE of the UI faces, and the only place it is written:
 *
 *     advance = round(units * em_px * q / (units_per_em * 4)), halves up
 *
 * -- the face's own advance at em_px * q / 4 device pixels per em, rounded to
 * a whole device pixel per glyph, at THIS scale. Not ToriRSChrome_ScalePx of
 * a 1x advance: an outline has no 1x pixel grid to keep, and rounding twice
 * would make 150 % text a pixel a glyph looser than its drawing. Layout
 * measures with it (ToriRSChrome_GlyphAdvanceQ, through the table below) and
 * the bake steps the atlas's pen with the number GlyphAdvanceQ returns
 * (ToriRSChromeGlyphs_RasteriseUi asserts every byte), so a run measures to
 * the width it paints at.
 */
static int
dbg_ui_advance_px(struct DbgUiFace const* face, int q, int units)
{
    int const den = face->units_per_em * TORIRS_CHROME_SCALE_Q_ONE;
    return (2 * units * face->em_px * q + den) / (2 * den);
}

static int const*
dbg_advance_table(int font_slot, int q)
{
    int slot;

    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    /* A UI face has no baked tier: every scale, the whole ones included, is
     * the arithmetic above, filled once per (slot, q) like the fractional
     * game tables. */
    if( dbg_ui_face(font_slot) )
    {
        if( !g_dbg_adv_q[font_slot][q] )
        {
            struct DbgUiFace const* face = dbg_ui_face(font_slot);
            int* table = dbg_adv_q_new();
            for( int c = 0; c < 256; c++ )
                table[c] = dbg_ui_advance_px(
                    face, q, ToriRSChrome_FontAdvanceUnits(font_slot, (unsigned char)c));
            return dbg_adv_q_publish(font_slot, q, table);
        }
        return g_dbg_adv_q[font_slot][q];
    }
    if( q % TORIRS_CHROME_SCALE_Q_ONE == 0 )
        return dbg_tier_advance_table(font_slot, q / TORIRS_CHROME_SCALE_Q_ONE);
    /* The tier tables resolve an unknown slot as SMALL; so does this. */
    slot = font_slot == TORIRS_CHROME_FONT_MENU || font_slot == TORIRS_CHROME_FONT_BODY
               ? font_slot
               : TORIRS_CHROME_FONT_SMALL;
    if( !g_dbg_adv_q[slot][q] )
    {
        int const* base = dbg_tier_advance_table(slot, 1);
        int* table = dbg_adv_q_new();
        for( int c = 0; c < 256; c++ )
            table[c] = ToriRSChrome_ScalePx(q, base[c]);
        return dbg_adv_q_publish(slot, q, table);
    }
    return g_dbg_adv_q[slot][q];
}

int
ToriRSChrome_FontLineHeight(int font_slot, int scale)
{
    assert(scale >= TORIRS_CHROME_SCALE_MIN);
    assert(scale <= TORIRS_CHROME_SCALE_MAX);
    /* A UI face's ascent is a whole 1x pixel count, so a whole scale is the
     * plain multiple and a fractional one ScalePx of it (the Q form below):
     * the baseline is a whole device row either way. */
    if( dbg_ui_face(font_slot) )
        return dbg_ui_face(font_slot)->ascent_px * scale;
    switch( font_slot )
    {
    case TORIRS_CHROME_FONT_MENU:
        return scale == 3   ? ToriRSChromeFont_Menu3x_LINE_HEIGHT
               : scale == 2 ? ToriRSChromeFont_Menu2x_LINE_HEIGHT
                            : ToriRSChromeFont_Menu_LINE_HEIGHT;
    case TORIRS_CHROME_FONT_BODY:
        return scale == 3   ? ToriRSChromeFont_Body3x_LINE_HEIGHT
               : scale == 2 ? ToriRSChromeFont_Body2x_LINE_HEIGHT
                            : ToriRSChromeFont_Body_LINE_HEIGHT;
    default:
        return scale == 3   ? ToriRSChromeFont_Small3x_LINE_HEIGHT
               : scale == 2 ? ToriRSChromeFont_Small2x_LINE_HEIGHT
                            : ToriRSChromeFont_Small_LINE_HEIGHT;
    }
}

int
ToriRSChrome_FontLineBox(int font_slot, int scale)
{
    assert(scale >= TORIRS_CHROME_SCALE_MIN);
    assert(scale <= TORIRS_CHROME_SCALE_MAX);
    if( dbg_ui_face(font_slot) )
        return dbg_ui_face(font_slot)->line_box_px * scale;
    switch( font_slot )
    {
    case TORIRS_CHROME_FONT_MENU:
        return scale == 3   ? ToriRSChromeFont_Menu3x_LINE_BOX
               : scale == 2 ? ToriRSChromeFont_Menu2x_LINE_BOX
                            : ToriRSChromeFont_Menu_LINE_BOX;
    case TORIRS_CHROME_FONT_BODY:
        return scale == 3   ? ToriRSChromeFont_Body3x_LINE_BOX
               : scale == 2 ? ToriRSChromeFont_Body2x_LINE_BOX
                            : ToriRSChromeFont_Body_LINE_BOX;
    default:
        return scale == 3   ? ToriRSChromeFont_Small3x_LINE_BOX
               : scale == 2 ? ToriRSChromeFont_Small2x_LINE_BOX
                            : ToriRSChromeFont_Small_LINE_BOX;
    }
}

int
ToriRSChrome_FontLineHeightQ(int font_slot, int q)
{
    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    if( q % TORIRS_CHROME_SCALE_Q_ONE == 0 )
        return ToriRSChrome_FontLineHeight(font_slot, q / TORIRS_CHROME_SCALE_Q_ONE);
    return ToriRSChrome_ScalePx(q, ToriRSChrome_FontLineHeight(font_slot, 1));
}

int
ToriRSChrome_FontLineBoxQ(int font_slot, int q)
{
    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    if( q % TORIRS_CHROME_SCALE_Q_ONE == 0 )
        return ToriRSChrome_FontLineBox(font_slot, q / TORIRS_CHROME_SCALE_Q_ONE);
    return ToriRSChrome_ScalePx(q, ToriRSChrome_FontLineBox(font_slot, 1));
}

int
ToriRSChrome_GlyphAdvanceQ(int font_slot, int q, unsigned char c)
{
    return dbg_advance_table(font_slot, q)[c];
}

int
ToriRSChrome_MeasureTextQ(int font_slot, int q, char const* text)
{
    int const* adv = dbg_advance_table(font_slot, q);
    int w = 0;
    unsigned char const* p;

    assert(text);
    for( p = (unsigned char const*)text; *p; p++ )
        w += adv[*p];
    return w;
}

int
ToriRSChrome_MeasureText(int font_slot, int scale, char const* text)
{
    return ToriRSChrome_MeasureTextQ(font_slot, scale * TORIRS_CHROME_SCALE_Q_ONE, text);
}

/** Width of the first `len` bytes — what the caret position is measured from. */
static int
dbg_measure_prefix(int font_slot, int q, char const* text, int len)
{
    int const* adv = dbg_advance_table(font_slot, q);
    int w = 0;

    for( int i = 0; i < len && text[i]; i++ )
        w += adv[(unsigned char)text[i]];
    return w;
}

int
ToriRSChrome_WrapText(
    int font_slot,
    int scale,
    char const* text,
    int width,
    int* out_start,
    int* out_len,
    int max_lines)
{
    return ToriRSChrome_WrapTextQ(
        font_slot, scale * TORIRS_CHROME_SCALE_Q_ONE, text, width, out_start, out_len,
        max_lines);
}

int
ToriRSChrome_WrapTextQ(
    int font_slot,
    int q,
    char const* text,
    int width,
    int* out_start,
    int* out_len,
    int max_lines)
{
    int const* adv = dbg_advance_table(font_slot, q);
    int lines = 0;
    int i = 0;
    int done = 0;

    assert(text);
    assert(max_lines > 0);

    while( !done && lines < max_lines )
    {
        int const start = i;
        /* Byte after the last space that still fit, so a break lands BETWEEN
         * words. -1 while the line has held no space yet, which is what makes
         * a single word wider than the box break where it runs out instead of
         * backing up to the start of the line and never advancing. */
        int space = -1;
        int wrapped = 0;
        int px = 0;
        int end;

        while( text[i] && text[i] != '\n' )
        {
            int const a = adv[(unsigned char)text[i]];
            /* `i > start` so a box narrower than one glyph still consumes
             * one per line rather than looping forever on the same byte. */
            if( width > 0 && px + a > width && i > start )
            {
                wrapped = 1;
                break;
            }
            px += a;
            if( text[i] == ' ' )
                space = i + 1;
            i++;
        }
        end = i;
        if( wrapped && space > start && space < i )
        {
            /* The trailing space stays on the line it ended -- it is invisible
             * where it is drawn, and keeping the slices CONTIGUOUS is what
             * lets a caret offset be turned back into a line and a column. */
            end = space;
            i = space;
        }
        if( out_start )
            out_start[lines] = start;
        if( out_len )
            out_len[lines] = end - start;
        lines++;
        if( wrapped )
            continue;
        if( text[i] == '\n' )
            i++; /* ...and the empty line after a trailing one still counts. */
        else
            done = 1;
    }
    return lines;
}

/* ---- small helpers ------------------------------------------------------- */

/* Defined with the dropdown machinery below; needed earlier by SetHidden. */
static void
dbg_dropdown_close(struct ToriRSChrome* ui);

/* Defined with the layout below; SetText and SetLabel ask whether a change
 * moved the row's height. */
static int
dbg_widget_height(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w);

/* Likewise: ToriRSChrome_SetSurface damages the list where it stood. */
static struct ToriRSChromeRect
dbg_dropdown_rect(struct ToriRSChrome const* ui);

/*
 * THE one answer to "where does the box start" -- widths, draws, hit tests and
 * the dropdown popup all ask dbg_row_box_offset / dbg_row_box_top, which is
 * what keeps a popup opening under the box it belongs to rather than under
 * where the box would have been.
 */

/* Defined with the panel machinery below; needed here by the content column. */
static int
dbg_panel_is_framed(struct ToriRSChrome const* ui, struct ToriRSChromePanel const* p);

/**
 * The column the rows are laid out in, for a panel that HAS a stated width.
 *
 * Zero for a panel sized BY its content: there is no width to lay out against
 * until the rows have been measured, and measuring them is what the answer
 * would be feeding. The borders, the pads and the scrollbar come off, because
 * none of them is room a row may use.
 */
static int
dbg_panel_content_w(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromePanel const* p;
    int edge;
    int width;

    assert(ui);
    if( panel < 0 || panel >= TORIRS_CHROME_MAX_PANELS )
        return 0;
    p = &ui->panels[panel];
    if( p->fixed_w <= 0 )
        return 0;
    edge = dbg_panel_is_framed(ui, p) ? DBG_FRAME : DBG_RULE;
    width = p->fixed_w - 2 * edge - 2 * DBG_PAD_X - (p->scrollable ? DBG_SCROLL_W : 0);
    return width > 0 ? width : 0;
}

/**
 * The label column of a labelled row.
 *
 * TORIRS_CHROME_M_LABEL_W is the column AT THE AUTHORED WIDTH: 104 pixels of
 * the 320-logical settings pane, which is a shade under a third of its content
 * column. A panel with a stated width is a different page -- the plugin window
 * at fullscreen is the whole canvas -- and holding the column at 104 there is
 * what made three rows of Feature Flags stack their select onto a second line
 * with six hundred pixels of the first line empty beside the caption, wearing
 * a treatment the other thirteen rows did not. The justification for stacking
 * ("a settings row whose name you cannot read is not a settings row") is about
 * a caption that has nowhere to go; at that width it has somewhere to go.
 *
 * So: a third of the content column, never less than the authored 104. It is a
 * function of the PANEL'S WIDTH and of nothing else -- not of the labels in it
 * -- which keeps the property dbg_row_box_offset was written for: every row in
 * a panel shares one column, and renaming a setting reflows nothing. A
 * content-sized panel keeps the authored column, because its rows are given
 * their natural width and have no column to be squeezed into.
 */
static int
dbg_row_label_w(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    int const column = dbg_panel_content_w(ui, w->panel) / 3;
    return column > DBG_LABEL_W ? column : DBG_LABEL_W;
}

/**
 * Is this row's caption too long for the label column, so that it takes a line
 * of its own above the control?
 *
 * The column is 104 pixels and a settings panel is 320: a caption that does
 * not fit used to be drawn from the row's left edge anyway, straight under the
 * field box that is painted after it. The visible result is a name with its
 * second half missing -- not truncated with the box beside it, but sliced off
 * BY the box, which reads as a rendering fault rather than as a long name.
 *
 * Clipping it to the column instead would only make the slice tidy; the name
 * would still be unreadable, and a settings row whose name you cannot read is
 * not a settings row. So a long caption gets the whole row width and the
 * control goes underneath it, which is the shape a multiline field already
 * has (@see TORIRS_CHROME_W_TEXTAREA) and the shape the reference's own wider
 * settings rows have.
 *
 * Measured against dbg_row_label_w and not against the authored constant: at a
 * width where the caption fits beside the box, stacking it is a second
 * treatment for no reason a reader of the page can see.
 *
 * A theme may ask it of every dropdown (`dropdown_label_above`): a box in what
 * the caption leaves of a narrow pane cuts its options short.
 *
 * Only the three kinds that put a BOX in the label row's right-hand column
 * answer yes. A checkbox or a list row draws its name in the space the control
 * does not use and has no column to overrun.
 */
static int
dbg_row_label_stacked(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    if( !w->label[0] )
        return 0;
    if( w->kind != TORIRS_CHROME_W_TEXTINPUT && w->kind != TORIRS_CHROME_W_DROPDOWN &&
        w->kind != TORIRS_CHROME_W_COLORPICK )
        return 0;
    if( w->kind == TORIRS_CHROME_W_DROPDOWN && !w->menu_mode && ui->theme.dropdown_label_above )
        return 1;
    return ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label) +
               DBG_ROW_NAME_GAP >
           dbg_row_label_w(ui, w);
}

/**
 * Offset from a labelled row's left edge to its control box.
 *
 * Zero for a STACKED row, whose caption is not beside the box at all.
 */
static int
dbg_row_box_offset(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    /*
     * A FIXED column, not one measured from the labels in the panel.
     *
     * Measured was the old behaviour and it moves every field in the panel
     * sideways the moment one label changes -- a plugin renaming a setting
     * reflows the whole page. Fixed is also what the other presentations lay
     * out, so a panel keeps its shape across a change of executor.
     *
     * An UNLABELLED row gets no column at all rather than an empty one: there
     * is nothing to line it up with, and reserving 104 pixels for a caption
     * that will never be drawn is how a lone dropdown in a 210-wide panel ends
     * up half the width of the panel holding it.
     */
    if( dbg_row_label_stacked(ui, w) )
        return 0;
    return w->label[0] ? dbg_row_label_w(ui, w) : 0;
}

/** Offset from a row's top to its control box. A stacked row spends its first
 *  line on the caption; every other row puts the box at the top. */
static int
dbg_row_box_top(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    return dbg_row_label_stacked(ui, w) ? DBG_ROW_H : 0;
}

/**
 * Natural width of a row that puts a box in the label row, given the box's own
 * want.
 *
 * Stacked, the two are on separate lines and the row wants whichever is wider
 * -- asking for caption PLUS box would demand a panel twice as wide as
 * anything on the row, which is how a stacked row would end up widening the
 * window it was introduced to fit inside.
 */
static int
dbg_row_stacked_width(
    struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w, int box_w)
{
    if( !dbg_row_label_stacked(ui, w) )
        return dbg_row_box_offset(ui, w) + box_w;

    int const label_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label);
    return label_w > box_w ? label_w : box_w;
}

/* ---- a multiline field's geometry ----------------------------------------
 *
 * ONE arithmetic for the box, the strip the glyphs go in, and where a byte
 * offset lands among them -- asked by the layout, the draw, the hit test and
 * the key handler alike. Two of those computing it separately is a caret drawn
 * where the user did not click, which is the failure a shared helper prevents
 * here for the same reason dbg_row_box_offset prevents it for a one-line row.
 */

/** Visible lines of a multiline field, clamped. @see ToriRSChrome_TextArea. */
static int
dbg_textarea_rows(struct ToriRSChromeWidget const* w)
{
    int rows = w->rows > 0 ? w->rows : TORIRS_CHROME_M_TEXTAREA_ROWS;
    if( rows > TORIRS_CHROME_M_TEXTAREA_ROWS_MAX )
        rows = TORIRS_CHROME_M_TEXTAREA_ROWS_MAX;
    return rows;
}

/** Pitch of one wrapped line: the row face's own line box, so a re-bake at
 *  another size reflows instead of overlapping. */
static int
dbg_textarea_line_h(struct ToriRSChrome const* ui)
{
    return ToriRSChrome_FontLineBoxQ(ui->theme.font_row, ui->scale_q);
}

/** Height of the field box alone, without the caption line above it. */
static int
dbg_textarea_box_h(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    return dbg_textarea_rows(w) * dbg_textarea_line_h(ui) + 2 * DBG_TEXTAREA_PAD_Y +
           2 * DBG_RULE;
}

/** The field box, from the row box the layout resolved onto the widget. */
static struct ToriRSChromeRect
dbg_textarea_box(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    struct ToriRSChromeRect box;
    /* The caption is a line of its own ABOVE the box -- the reference's own
     * shape, and the reason a multiline row is not laid out in the label
     * column. @see TORIRS_CHROME_W_TEXTAREA. */
    box.x = w->x;
    box.y = w->y + (w->label[0] ? DBG_ROW_H : 0);
    box.w = w->w;
    box.h = dbg_textarea_box_h(ui, w);
    return box;
}

/** Where the glyphs go inside that box: inside the frame, inside the padding. */
static struct ToriRSChromeRect
dbg_textarea_inner(struct ToriRSChrome const* ui, struct ToriRSChromeRect box)
{
    struct ToriRSChromeRect in;
    in.x = box.x + DBG_RULE + DBG_INPUT_PAD_X;
    in.y = box.y + DBG_RULE + DBG_TEXTAREA_PAD_Y;
    in.w = box.w - 2 * (DBG_RULE + DBG_INPUT_PAD_X);
    in.h = box.h - 2 * (DBG_RULE + DBG_TEXTAREA_PAD_Y);
    if( in.w < 0 )
        in.w = 0;
    if( in.h < 0 )
        in.h = 0;
    return in;
}

/** Break this widget's value at its own box width. @return the line count. */
static int
dbg_textarea_wrap(
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* w,
    int* starts,
    int* lens)
{
    struct ToriRSChromeRect const in = dbg_textarea_inner(ui, dbg_textarea_box(ui, w));
    return ToriRSChrome_WrapTextQ(
        ui->theme.font_row, ui->scale_q, w->text, in.w, starts, lens,
        DBG_TEXTAREA_LINES_MAX);
}

/**
 * Which display line a byte offset is on.
 *
 * The LAST line that contains it, and that is the interesting half: a soft
 * wrap leaves one offset on two lines -- the end of the line it broke and the
 * start of the next -- and putting the caret on the later of them is what makes
 * typing at a wrap appear where the glyph will land. A HARD newline has no such
 * ambiguity, because the '\n' itself takes an offset that belongs to neither.
 */
static int
dbg_textarea_line_of(int const* starts, int const* lens, int count, int caret)
{
    int line = 0;
    for( int i = 0; i < count; i++ )
        if( caret >= starts[i] && caret <= starts[i] + lens[i] )
            line = i;
    return line;
}

/** Pixel width of `line`'s first `col` bytes -- where the caret is drawn. */
static int
dbg_textarea_col_px(
    struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w, int start, int col)
{
    return dbg_measure_prefix(ui->theme.font_row, ui->scale_q, w->text + start, col);
}

/** The column a click at `x_off` pixels into a line lands on. Rounds to the
 *  NEAREST gap between glyphs, which is where a caret is expected to go. */
static int
dbg_textarea_col_at(
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* w,
    int start,
    int len,
    int x_off)
{
    int const* adv = dbg_advance_table(ui->theme.font_row, ui->scale_q);
    int px = 0;
    int col = 0;

    while( col < len )
    {
        int const a = adv[(unsigned char)w->text[start + col]];
        if( px + a / 2 > x_off )
            break;
        px += a;
        col++;
    }
    return col;
}

/**
 * Bring the caret's line into view, and clamp the offset to the content.
 *
 * Run after every edit rather than at the draw, because the HIT TEST reads
 * `scroll` too: a click that lands on the line the draw showed has to address
 * the line the model thinks is there, and a scroll fixed up at draw time is one
 * frame behind every click.
 */
static void
dbg_textarea_scroll_to_caret(struct ToriRSChrome const* ui, struct ToriRSChromeWidget* w)
{
    int starts[DBG_TEXTAREA_LINES_MAX];
    int lens[DBG_TEXTAREA_LINES_MAX];
    int const count = dbg_textarea_wrap(ui, w, starts, lens);
    int const rows = dbg_textarea_rows(w);
    int const line = dbg_textarea_line_of(starts, lens, count, w->caret);

    if( w->scroll > line )
        w->scroll = line;
    if( w->scroll < line - rows + 1 )
        w->scroll = line - rows + 1;
    if( w->scroll > count - rows )
        w->scroll = count - rows;
    if( w->scroll < 0 )
        w->scroll = 0;
}


/** Is (x, y) inside `r`? The rect-taking form; dbg_point_in takes four ints. */
static int
dbg_point_in_rect(int x, int y, struct ToriRSChromeRect r)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static int
dbg_valid_panel(struct ToriRSChrome const* ui, int panel)
{
    return ui && panel >= 0 && panel < ui->panel_count;
}

static int
dbg_valid_widget(struct ToriRSChrome const* ui, int widget)
{
    return ui && widget >= 0 && widget < ui->widget_count &&
           ui->widgets[widget].kind != TORIRS_CHROME_W_FREE;
}

/* ---- attachment (compound windows) ----------------------------------------
 *
 * A panel attached under another (ToriRSChromePanel::attach_to) has its box
 * derived from the parent's at every Build (dbg_attach_layout), and the two
 * are one piece to every gesture. The helpers here answer "which panel is
 * the root of the compound this one is in" and "which visible panel hangs
 * under this one", and give the compound's outline; the gestures ask them
 * rather than reading attach_to themselves.
 */

/** The root of `panel`'s compound: its parent when attached, else itself. */
static int
dbg_attach_root(struct ToriRSChrome const* ui, int panel)
{
    assert(dbg_valid_panel(ui, panel));
    if( ui->panels[panel].attach_to >= 0 )
    {
        assert(dbg_valid_panel(ui, ui->panels[panel].attach_to));
        return ui->panels[panel].attach_to;
    }
    return panel;
}

/** The visible panel attached under `panel`, or -1. */
static int
dbg_attach_child(struct ToriRSChrome const* ui, int panel)
{
    assert(dbg_valid_panel(ui, panel));
    for( int i = 0; i < ui->panel_count; i++ )
        if( ui->panels[i].attach_to == panel && ui->panels[i].visible )
            return i;
    return -1;
}

/** The union of two boxes; an empty one contributes nothing. */
static struct ToriRSChromeRect
dbg_rect_union(struct ToriRSChromeRect a, struct ToriRSChromeRect b)
{
    struct ToriRSChromeRect r;
    int x1;
    int y1;

    if( a.w <= 0 || a.h <= 0 )
        return b;
    if( b.w <= 0 || b.h <= 0 )
        return a;
    r.x = a.x < b.x ? a.x : b.x;
    r.y = a.y < b.y ? a.y : b.y;
    x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
    y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    r.w = x1 - r.x;
    r.h = y1 - r.y;
    return r;
}

/** The compound's outline as last built: root and visible child together. */
static struct ToriRSChromeRect
dbg_panel_extent(struct ToriRSChrome const* ui, int panel)
{
    int const root = dbg_attach_root(ui, panel);
    int const child = dbg_attach_child(ui, root);
    struct ToriRSChromeRect r = ui->panels[root].last_rect;

    if( child >= 0 )
        r = dbg_rect_union(r, ui->panels[child].last_rect);
    return r;
}

static void
dbg_compound_apply(struct ToriRSChrome* ui, int root, int left, int top, int right, int bottom);

/* Defined with the dirty plumbing below; a restack repaints through it. */
static void
dbg_dirty_panel(struct ToriRSChrome* ui, int panel);

/* ---- the stacking order -----------------------------------------------------
 *
 * ONE order, read by ToriRSChrome_Build and by every hit test (2026-11-09).
 * Before it there were two things that happened to agree: Build drew the
 * panel array front to back, and eight hit tests each walked it back to
 * front. They agreed only while the array's order was the order anyone
 * wanted, and the map editor broke that: its docked groups' frames are
 * created at layout time, after the floating panels, so a floating panel was
 * drawn UNDER a docked group's title bar and tab strip, and a press on its
 * Close box closed the window whose title bar lay beneath it.
 *
 * The key, lowest first:
 *
 *   modal            a dialog is over every panel that is not one, and dialogs
 *                    among themselves keep the array's order (the last one
 *                    added is the one in front, ToriRSChrome_ModalPanel);
 *   layer            TORIRS_CHROME_LAYER_*, the compound root's;
 *   maximised        a maximised panel is over the rest of its layer;
 *   raise serial     the compound root's: the last raised is in front;
 *   index            what is left, and all there is on TORIRS_CHROME_LAYER_BASE.
 *
 * With every panel on BASE and nothing raised that is "ordinary panels by
 * index, then the maximised one, then the dialogs" -- the three passes Build
 * made before layers existed, so a chrome that never states a layer emits the
 * display list it always did.
 */

/** Whether panel `a` is drawn before -- under -- panel `b`. */
static int
dbg_z_under(struct ToriRSChrome const* ui, int a, int b)
{
    struct ToriRSChromePanel const* pa = &ui->panels[a];
    struct ToriRSChromePanel const* pb = &ui->panels[b];
    struct ToriRSChromePanel const* ra;
    struct ToriRSChromePanel const* rb;

    if( (pa->modal != 0) != (pb->modal != 0) )
        return pb->modal != 0;
    if( pa->modal )
        return a < b;
    ra = &ui->panels[dbg_attach_root(ui, a)];
    rb = &ui->panels[dbg_attach_root(ui, b)];
    if( ra->layer != rb->layer )
        return ra->layer < rb->layer;
    if( (pa->maximised != 0) != (pb->maximised != 0) )
        return pb->maximised != 0;
    if( ra->raise_serial != rb->raise_serial )
        return ra->raise_serial < rb->raise_serial;
    return a < b;
}

/**
 * Every panel, visible or not, in drawing order: `order[0]` is drawn first
 * (at the bottom) and `order[count - 1]` last (on top). A hit test walks it
 * from the end. @return the count, ui->panel_count.
 *
 * Computed, not kept: the key is five small fields of at most 64 panels, an
 * insertion sort of an array that is already in order on every chrome that
 * states no layer costs one compare a panel, and a kept list is one more
 * thing a setter can forget to refresh.
 */
static int
dbg_z_order(struct ToriRSChrome const* ui, int* order)
{
    int const count = ui->panel_count;

    for( int i = 0; i < count; i++ )
    {
        int at = i;
        while( at > 0 && dbg_z_under(ui, i, order[at - 1]) )
        {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = i;
    }
    return count;
}

/** The compound `panel` is in was restacked: both of its panels repaint (a
 *  change of order changes only the pixels inside the box that moved). */
static void
dbg_z_changed(struct ToriRSChrome* ui, int panel)
{
    int const root = dbg_attach_root(ui, panel);

    dbg_dirty_panel(ui, root);
    for( int i = 0; i < ui->panel_count; i++ )
        if( ui->panels[i].attach_to == root && ui->panels[i].visible )
            dbg_dirty_panel(ui, i);
}

/** Give the compound `panel` is in the next raise serial: the top of its
 *  layer. Never on TORIRS_CHROME_LAYER_BASE, where the array is the order. */
static void
dbg_z_raise(struct ToriRSChrome* ui, int panel)
{
    int const root = dbg_attach_root(ui, panel);
    struct ToriRSChromePanel* r = &ui->panels[root];

    if( r->layer == TORIRS_CHROME_LAYER_BASE )
        return;
    /* Already the last one raised: nothing moves, nothing repaints. */
    if( r->raise_serial == ui->raise_serial && r->raise_serial > 0 )
        return;
    r->raise_serial = ++ui->raise_serial;
    dbg_z_changed(ui, panel);
}

/** The raise a PRESS makes: only on TORIRS_CHROME_LAYER_FLOAT, the windows
 *  that are worked in and overlap one another. Pressing a bar on _TOP does
 *  not restack the bars. (Being SHOWN raises on either layer: dbg_z_raise.) */
static void
dbg_z_raise_float(struct ToriRSChrome* ui, int panel)
{
    if( ui->panels[dbg_attach_root(ui, panel)].layer == TORIRS_CHROME_LAYER_FLOAT )
        dbg_z_raise(ui, panel);
}

void
ToriRSChrome_PanelSetLayer(struct ToriRSChrome* ui, int panel, int layer)
{
    struct ToriRSChromePanel* p;

    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    assert(layer >= TORIRS_CHROME_LAYER_BASE);
    assert(layer <= TORIRS_CHROME_LAYER_TOP);
    p = &ui->panels[panel];
    if( p->layer == layer )
        return;
    p->layer = layer;
    /* Onto a layer that raises: in front of what is already there. Back to
     * BASE: no raise to remember, the array's order again. */
    p->raise_serial = layer == TORIRS_CHROME_LAYER_BASE ? 0 : ++ui->raise_serial;
    dbg_z_changed(ui, panel);
}

int
ToriRSChrome_PanelLayer(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return ui->panels[dbg_attach_root(ui, panel)].layer;
}

void
ToriRSChrome_PanelRaise(struct ToriRSChrome* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    dbg_z_raise(ui, panel);
}

void
ToriRSChrome_PanelAttach(struct ToriRSChrome* ui, int panel, int parent)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    assert(parent < 0 || dbg_valid_panel(ui, parent));
    assert(parent != panel);
    assert(ui->panels[panel].style == TORIRS_CHROME_PANEL_WINDOW);
    if( parent >= 0 )
    {
        assert(ui->panels[parent].style == TORIRS_CHROME_PANEL_WINDOW);
        /* No chains: a parent is never itself attached. */
        assert(ui->panels[parent].attach_to < 0);
        /* And nothing hangs under the panel being attached. */
        for( int i = 0; i < ui->panel_count; i++ )
            assert(ui->panels[i].attach_to != panel);
    }
    if( ui->panels[panel].attach_to == parent )
        return;
    ui->panels[panel].attach_to = parent;
    ui->dirty = 1;
    ui->panels[panel].dirty = 1;
}

int
ToriRSChrome_PanelAttachedTo(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return ui->panels[panel].attach_to;
}

int
ToriRSChrome_PanelAttachedChild(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return dbg_attach_child(ui, panel);
}

struct ToriRSChromeRect
ToriRSChrome_PanelExtent(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return dbg_panel_extent(ui, panel);
}

void
ToriRSChrome_SetModifiers(struct ToriRSChrome* ui, unsigned mods)
{
    assert(ui);
    ui->mods = (int)mods;
}

/* ---- retained executor change queue ------------------------------------ */

static void
dbg_change_indexes_clear(struct ToriRSChrome* ui)
{
    memset(ui->change_pending_panel, 0, sizeof(ui->change_pending_panel));
    /* Not made until the first widget: then there is nothing to clear. */
    if( ui->change_pending_widget )
        memset(
            ui->change_pending_widget,
            0,
            TORIRS_CHROME_MAX_WIDGETS * sizeof(*ui->change_pending_widget));
    memset(ui->change_panel_head, 0, sizeof(ui->change_panel_head));
    ui->change_pending_check_style = 0;
    ui->change_pending_scale = 0;
}

void
ToriRSChrome_ChangeJournalAcknowledge(struct ToriRSChrome* ui)
{
    assert(ui);
    ui->change_count = 0;
    ui->change_lost = 0;
    dbg_change_indexes_clear(ui);
}

/** Turn an entry into a no-op without moving later structural records. */
static void
dbg_change_tombstone(struct ToriRSChrome* ui, int at)
{
    struct ToriRSChromeChange* change;

    if( at < 0 || at >= ui->change_count )
        return;
    change = &ui->changes[at];
    if( change->kind == TORIRS_CHROME_CHANGE_PANEL &&
        change->panel >= 0 && change->panel < TORIRS_CHROME_MAX_PANELS &&
        ui->change_pending_panel[change->panel] == at + 1 )
        ui->change_pending_panel[change->panel] = 0;
    if( change->kind == TORIRS_CHROME_CHANGE_WIDGET &&
        change->widget >= 0 && change->widget < TORIRS_CHROME_MAX_WIDGETS &&
        ui->change_pending_widget[change->widget] == at + 1 )
        ui->change_pending_widget[change->widget] = 0;
    if( change->kind == TORIRS_CHROME_CHANGE_CHECK_STYLE &&
        ui->change_pending_check_style == at + 1 )
        ui->change_pending_check_style = 0;
    if( change->kind == TORIRS_CHROME_CHANGE_SCALE && ui->change_pending_scale == at + 1 )
        ui->change_pending_scale = 0;
    /* Preserve next_panel_change: a panel-chain walk may still need it to
     * reach older entries after this one was made irrelevant by a remove. */
    change->kind = 0;
    change->flags = 0;
}

/**
 * Queue one semantic node refresh, coalescing repeated writes to that same
 * retained identity. Values stay in the authoritative model and are read only
 * when the executor drains the queue; ten writes before one tick therefore
 * become one comparison against the executor's last delivered value.
 *
 * The pending indexes make the common lookup one bounded array access. This
 * matters when a settings rebuild touches hundreds of distinct nodes and then
 * adjusts them again before the browser tick: a backwards journal scan turned
 * that ordinary burst into quadratic mutation work.
 */
static void
dbg_change_push(
    struct ToriRSChrome* ui,
    int kind,
    int panel,
    int widget,
    int serial,
    uint32_t flags)
{
    struct ToriRSChromeChange* change;
    int* pending = NULL;
    int at;

    assert(ui);
    if( ui->change_lost )
        return;
    if( !ui->changes )
        ui->changes = dbg_storage_make(ui, (size_t)dbg_change_capacity(ui), sizeof(*ui->changes));
    if( kind == TORIRS_CHROME_CHANGE_PANEL &&
        panel >= 0 && panel < TORIRS_CHROME_MAX_PANELS )
        pending = &ui->change_pending_panel[panel];
    else if( kind == TORIRS_CHROME_CHANGE_WIDGET &&
             widget >= 0 && widget < TORIRS_CHROME_MAX_WIDGETS )
        pending = &ui->change_pending_widget[widget];
    else if( kind == TORIRS_CHROME_CHANGE_CHECK_STYLE )
        pending = &ui->change_pending_check_style;
    else if( kind == TORIRS_CHROME_CHANGE_SCALE )
        pending = &ui->change_pending_scale;

    if( pending && *pending > 0 && *pending <= ui->change_count )
    {
        change = &ui->changes[*pending - 1];
        if( change->kind == kind && change->panel == panel &&
            change->widget == widget && change->serial == serial )
        {
            change->flags |= flags;
            return;
        }
    }
    if( ui->change_count >= dbg_change_capacity(ui) )
    {
        /* Losing even one delta makes every later one unsafe to apply. The
         * next Run answers with one authoritative full snapshot. */
        ui->change_count = 0;
        ui->change_lost = 1;
        dbg_change_indexes_clear(ui);
        return;
    }
    at = ui->change_count++;
    change = &ui->changes[at];
    change->kind = kind;
    change->panel = panel;
    change->widget = widget;
    change->serial = serial;
    change->flags = flags;
    change->next_panel_change = 0;
    if( panel >= 0 && panel < TORIRS_CHROME_MAX_PANELS )
    {
        change->next_panel_change = ui->change_panel_head[panel];
        ui->change_panel_head[panel] = at + 1;
    }
    if( pending )
        *pending = at + 1;
}

static void
dbg_change_panel(struct ToriRSChrome* ui, int panel, uint32_t flags)
{
    dbg_change_push(ui, TORIRS_CHROME_CHANGE_PANEL, panel, -1, 0, flags);
}

static void
dbg_change_widget(struct ToriRSChrome* ui, int widget, uint32_t flags)
{
    if( !dbg_valid_widget(ui, widget) )
        return;
    dbg_change_push(
        ui,
        TORIRS_CHROME_CHANGE_WIDGET,
        ui->widgets[widget].panel,
        widget,
        ui->widgets[widget].serial,
        flags);
}

static void
dbg_change_widget_layout(struct ToriRSChrome* ui, int widget, uint32_t flags)
{
    if( !dbg_valid_widget(ui, widget) )
        return;
    dbg_change_widget(ui, widget, flags);
    dbg_change_panel(
        ui,
        ui->widgets[widget].panel,
        TORIRS_CHROME_CHANGE_PANEL_RECT);
}

/**
 * Forget pending work made irrelevant by closing and replacing a whole panel.
 * This runs at mutation time, not executor time, and bounds Reset's eventual
 * drain to one CLOSE plus the nodes that were actually rebuilt afterwards.
 */
static void
dbg_change_discard_panel(struct ToriRSChrome* ui, int panel)
{
    int link;

    if( ui->change_lost || panel < 0 || panel >= TORIRS_CHROME_MAX_PANELS )
        return;
    link = ui->change_panel_head[panel];
    while( link > 0 )
    {
        int const at = link - 1;
        link = ui->changes[at].next_panel_change;
        dbg_change_tombstone(ui, at);
    }
    ui->change_panel_head[panel] = 0;
}

static void
dbg_change_widget_remove(struct ToriRSChrome* ui, int widget)
{
    struct ToriRSChromeWidget const* w;
    int pending;

    if( !dbg_valid_widget(ui, widget) || ui->change_lost )
        return;
    w = &ui->widgets[widget];
    /* A refresh for an identity removed before presentation can be dropped.
     * The REMOVE below remains, because the shadow decides in O(1) whether
     * that identity had ever reached the executor. */
    pending = ui->change_pending_widget[widget];
    if( pending > 0 && pending <= ui->change_count )
    {
        struct ToriRSChromeChange const* change = &ui->changes[pending - 1];
        if( change->kind == TORIRS_CHROME_CHANGE_WIDGET &&
            change->widget == widget && change->serial == w->serial )
            dbg_change_tombstone(ui, pending - 1);
    }
    dbg_change_push(
        ui,
        TORIRS_CHROME_CHANGE_WIDGET_REMOVE,
        w->panel,
        widget,
        w->serial,
        0);
}

/**
 * Does this row take part in layout, drawing and hit testing?
 *
 * The one answer, asked by the measuring pass, the drawing pass and the hit
 * test alike. Skipping in only one of them is the bug this exists to prevent:
 * a row measured but not drawn leaves a hole, and a row drawn but not measured
 * runs off the bottom border -- both of which this file has had before, which
 * is why the comment at the drawing site says so.
 */
static int
dbg_widget_shown(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    if( w->hidden || w->kind == TORIRS_CHROME_W_FREE )
        return 0;
    /* A row belonging to no tab in particular shows on all of them; one with a
     * tab shows only on its own. The strip itself carries -1, so it survives
     * every switch -- a strip that hid itself could not be clicked back. */
    if( w->tab >= 0 && w->tab != ui->panels[w->panel].active_tab )
        return 0;
    return 1;
}

static void
dbg_copy(char* dst, int cap, char const* src)
{
    int i = 0;
    if( src )
        for( ; i < cap - 1 && src[i]; i++ )
            dst[i] = src[i];
    dst[i] = '\0';
}

/**
 * Hash exactly the option text an executor can receive.
 *
 * Option storage is borrowed, so pointer equality cannot detect a caller that
 * refilled the same buffers. The command seam copies at most INPUT_MAX - 1
 * bytes of each string; hashing the same bounded representation both avoids
 * unbounded reads and treats differences that cannot cross that seam as the
 * same retained value. Length bytes separate adjacent entries unambiguously.
 */
static uint64_t
dbg_options_hash(char const* const* options, int option_count)
{
    uint64_t hash = 14695981039346656037ULL;

    /* null-sentinel: NULL hashes as its own value */
    if( !options || option_count <= 0 )
        return hash;
    for( int i = 0; i < option_count; i++ )
    {
        char const* text = options[i];
        uint32_t len = 0;

        if( text )
            while( len < TORIRS_CHROME_INPUT_MAX - 1 && text[len] )
                len++;
        for( int byte = 0; byte < 4; byte++ )
        {
            hash ^= (len >> (byte * 8)) & 0xffu;
            hash *= 1099511628211ULL;
        }
        for( uint32_t byte = 0; byte < len; byte++ )
        {
            hash ^= (unsigned char)text[byte];
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

/** The one option-list bound shared by the retained model and wire runtime. */
static int
dbg_option_count(char const* const* options, int option_count)
{
    if( option_count <= 0 )
        return 0;
    assert(options);
    return option_count > TORIRS_CHROME_OPTION_MAX
               ? TORIRS_CHROME_OPTION_MAX
               : option_count;
}

/** Clamp one borrowed list against both its own and the page-wide budget. */
static int
dbg_legacy_option_count(
    struct ToriRSChrome const* ui,
    int widget,
    char const* const* options,
    int option_count)
{
    int old_count = 0;
    int used;
    int available;
    int count = dbg_option_count(options, option_count);

    assert(ui);
    if( dbg_valid_widget(ui, widget) && !ui->widgets[widget].structured_options )
        old_count = ui->widgets[widget].option_count;
    used = ui->legacy_option_count - old_count;
    if( used < 0 )
        used = 0;
    available = TORIRS_CHROME_LEGACY_OPTIONS_TOTAL_MAX - used;
    if( available < 0 )
        available = 0;
    return count < available ? count : available;
}

/** Account an atomically replaced borrowed list after its new count is known. */
static void
dbg_legacy_options_commit(struct ToriRSChrome* ui, int widget, int count)
{
    int old_count = 0;

    assert(ui);
    assert(count >= 0 && count <= TORIRS_CHROME_OPTION_MAX);
    if( dbg_valid_widget(ui, widget) && !ui->widgets[widget].structured_options )
        old_count = ui->widgets[widget].option_count;
    ui->legacy_option_count -= old_count;
    if( ui->legacy_option_count < 0 )
        ui->legacy_option_count = 0;
    ui->legacy_option_count += count;
    assert(ui->legacy_option_count <= TORIRS_CHROME_LEGACY_OPTIONS_TOTAL_MAX);
}

static void
dbg_legacy_options_release(struct ToriRSChrome* ui, int widget)
{
    if( dbg_valid_widget(ui, widget) && !ui->widgets[widget].structured_options )
    {
        ui->legacy_option_count -= ui->widgets[widget].option_count;
        if( ui->legacy_option_count < 0 )
            ui->legacy_option_count = 0;
    }
}

static void
dbg_hash_text(uint64_t* hash, char const* text, int limit)
{
    uint32_t len = 0;

    assert(hash);
    if( text )
        while( len < (uint32_t)(limit - 1) && text[len] )
            len++;
    for( int byte = 0; byte < 4; byte++ )
    {
        *hash ^= (len >> (byte * 8)) & 0xffu;
        *hash *= 1099511628211ULL;
    }
    for( uint32_t byte = 0; byte < len; byte++ )
    {
        *hash ^= (unsigned char)text[byte];
        *hash *= 1099511628211ULL;
    }
}

static uint64_t
dbg_structured_options_hash(
    struct ToriRSChromeSelectOptionInput const* options,
    int option_count)
{
    uint64_t hash = 1099511628211ULL; /* Distinct from a legacy label list. */

    /* null-sentinel: NULL hashes as its own value */
    if( !options || option_count <= 0 )
        return hash;
    for( int i = 0; i < option_count; i++ )
    {
        dbg_hash_text(&hash, options[i].value, TORIRS_CHROME_SELECT_VALUE_MAX);
        dbg_hash_text(&hash, options[i].label, TORIRS_CHROME_LABEL_MAX);
        dbg_hash_text(&hash, options[i].detail, TORIRS_CHROME_SELECT_DETAIL_MAX);
        hash ^= options[i].enabled ? 1u : 0u;
        hash *= 1099511628211ULL;
    }
    return hash;
}

static struct ToriRSChromeSelectOption const*
dbg_structured_option(
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* widget,
    int index)
{
    int at;

    assert(ui);
    assert(widget);
    if( !widget->structured_options || index < 0 || index >= widget->option_count )
        return NULL;
    at = widget->structured_option_first + index;
    if( widget->structured_option_first < 0 || at < 0 ||
        at >= ui->select_option_count )
        return NULL;
    return &ui->select_options[at];
}

static char const*
dbg_option_label(
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* widget,
    int index)
{
    struct ToriRSChromeSelectOption const* option =
        dbg_structured_option(ui, widget, index);

    if( option )
        return option->label;
    if( widget->options && index >= 0 && index < widget->option_count )
        return widget->options[index] ? widget->options[index] : "";
    return "";
}

/*
 * A label written "left\tright" -- a menu row and its chord ("Undo\tCtrl+Z"),
 * a hotkey row and its binding -- draws the part after the tab right-aligned
 * in the row. No tab: the whole string is the left part. The DOM executor
 * shows the tab as a space, which reads the same.
 */
static char const*
dbg_tab_split(
    char const* text,
    char* left,
    int left_size)
{
    char const* tab = text ? strchr(text, '\t') : NULL;
    int n;

    if( !tab )
        return NULL;
    n = (int)(tab - text);
    if( n >= left_size )
        n = left_size - 1;
    memcpy(left, text, (size_t)n);
    left[n] = '\0';
    return tab + 1;
}

/** The width a tabbed label needs: both parts and a gap between them. */
static int
dbg_measure_tabbed(
    int font_slot,
    int q,
    char const* text,
    int gap)
{
    char left[TORIRS_CHROME_INPUT_MAX];
    char const* right = dbg_tab_split(text, left, (int)sizeof(left));

    if( !right )
        return ToriRSChrome_MeasureTextQ(font_slot, q, text);
    return ToriRSChrome_MeasureTextQ(font_slot, q, left) + gap + ToriRSChrome_MeasureTextQ(font_slot, q, right);
}

static int
dbg_option_enabled(
    struct ToriRSChrome const* ui,
    struct ToriRSChromeWidget const* widget,
    int index)
{
    struct ToriRSChromeSelectOption const* option =
        dbg_structured_option(ui, widget, index);
    return option ? option->enabled : index >= 0 && index < widget->option_count;
}

/** Copy/repack the bounded structured pool atomically. */
static int
dbg_structured_options_replace(
    struct ToriRSChrome* ui,
    int widget,
    struct ToriRSChromeSelectOptionInput const* options,
    int option_count)
{
    struct ToriRSChromeSelectOption next[TORIRS_CHROME_SELECT_OPTIONS_MAX];
    int next_first[TORIRS_CHROME_MAX_WIDGETS];
    int count = 0;

    assert(ui);
    if( option_count < 0 || option_count > TORIRS_CHROME_SELECT_OPTIONS_MAX ||
        (option_count > 0 && !options) )
        return 0;
    for( int i = 0; i < TORIRS_CHROME_MAX_WIDGETS; i++ )
        next_first[i] = -1;
    for( int i = 0; i < ui->widget_count; i++ )
    {
        struct ToriRSChromeWidget const* other = &ui->widgets[i];

        if( i == widget || other->kind == TORIRS_CHROME_W_FREE ||
            !other->structured_options || other->option_count <= 0 )
            continue;
        if( other->structured_option_first < 0 ||
            other->structured_option_first + other->option_count > ui->select_option_count ||
            count + other->option_count > TORIRS_CHROME_SELECT_OPTIONS_MAX )
            return 0;
        next_first[i] = count;
        memcpy(
            &next[count],
            &ui->select_options[other->structured_option_first],
            (size_t)other->option_count * sizeof(next[0]));
        count += other->option_count;
    }
    if( count + option_count > TORIRS_CHROME_SELECT_OPTIONS_MAX )
        return 0;
    next_first[widget] = option_count > 0 ? count : -1;
    for( int i = 0; i < option_count; i++ )
    {
        struct ToriRSChromeSelectOption* destination = &next[count + i];

        if( !options[i].value || !options[i].label )
            return 0;
        memset(destination, 0, sizeof(*destination));
        dbg_copy(
            destination->value,
            TORIRS_CHROME_SELECT_VALUE_MAX,
            options[i].value);
        dbg_copy(destination->label, TORIRS_CHROME_LABEL_MAX, options[i].label);
        dbg_copy(
            destination->detail,
            TORIRS_CHROME_SELECT_DETAIL_MAX,
            options[i].detail);
        destination->enabled = options[i].enabled ? 1 : 0;
    }
    count += option_count;
    if( !ui->select_options )
        ui->select_options = dbg_storage_make(
            ui, TORIRS_CHROME_SELECT_OPTIONS_MAX, sizeof(*ui->select_options));
    memcpy(ui->select_options, next, (size_t)count * sizeof(next[0]));
    if( count < ui->select_option_count )
        memset(
            &ui->select_options[count],
            0,
            (size_t)(ui->select_option_count - count) * sizeof(next[0]));
    ui->select_option_count = count;
    for( int i = 0; i < ui->widget_count; i++ )
        if( i != widget && ui->widgets[i].kind != TORIRS_CHROME_W_FREE &&
            ui->widgets[i].structured_options )
            ui->widgets[i].structured_option_first = next_first[i];
    ui->widgets[widget].structured_option_first = next_first[widget];
    return 1;
}

/** Mark a panel for relayout. Also flags the model so Build stops being a no-op. */
static void
dbg_dirty_panel(struct ToriRSChrome* ui, int panel)
{
    if( !dbg_valid_panel(ui, panel) )
        return;
    ui->panels[panel].dirty = 1;
    /* Structural/layout dirtiness dominates any row paints already pending. */
    ui->panels[panel].paint_only_dirty = 0;
    ui->dirty = 1;
}

static void
dbg_dirty_widget(struct ToriRSChrome* ui, int widget)
{
    if( dbg_valid_widget(ui, widget) )
        dbg_dirty_panel(ui, ui->widgets[widget].panel);
}

static void
dbg_damage_add(struct ToriRSChrome* ui, struct ToriRSChromeRect r);

/** Repaint one stable row without claiming that its containing layout moved. */
static void
dbg_dirty_widget_paint(struct ToriRSChrome* ui, int widget)
{
    struct ToriRSChromeWidget const* w;
    struct ToriRSChromePanel* p;
    struct ToriRSChromeRect row;

    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    p = &ui->panels[w->panel];
    /* Do not weaken a structural dirty which arrived first. */
    if( !p->dirty )
        p->paint_only_dirty = 1;
    p->dirty = 1;
    ui->dirty = 1;
    row.x = w->x;
    row.y = w->y;
    row.w = w->w;
    row.h = w->h;
    dbg_damage_add(ui, row);
}

/** Union `r` into the accumulated invalid region. Empty boxes contribute nothing. */
static void
dbg_damage_add(struct ToriRSChrome* ui, struct ToriRSChromeRect r)
{
    int x0;
    int y0;
    int x1;
    int y1;

    if( r.w <= 0 || r.h <= 0 )
        return;
    if( ui->damage.w <= 0 || ui->damage.h <= 0 )
    {
        ui->damage = r;
        return;
    }
    x0 = ui->damage.x < r.x ? ui->damage.x : r.x;
    y0 = ui->damage.y < r.y ? ui->damage.y : r.y;
    x1 = ui->damage.x + ui->damage.w > r.x + r.w ? ui->damage.x + ui->damage.w : r.x + r.w;
    y1 = ui->damage.y + ui->damage.h > r.y + r.h ? ui->damage.y + ui->damage.h : r.y + r.h;
    ui->damage.x = x0;
    ui->damage.y = y0;
    ui->damage.w = x1 - x0;
    ui->damage.h = y1 - y0;
}

/* ---- lifecycle ----------------------------------------------------------- */

/* The pools made on first use (select_options, changes,
 * change_pending_widget, wrap_pool, vrows, graph_items): what a chrome holds
 * across an Init or a CopyConfig, which reset the chrome but must neither leak
 * nor share a table that is already made. */
struct ToriRSChromeTablesKept
{
    struct ToriRSChromeSelectOption* select_options;
    struct ToriRSChromeChange* changes;
    int* change_pending_widget;
    char* wrap_pool;
    struct ToriRSChromeVRow* vrows;
    struct ToriRSChromeGraphItem* graph_items;
};

static struct ToriRSChromeTablesKept
dbg_tables_take(struct ToriRSChrome const* ui)
{
    struct ToriRSChromeTablesKept kept = { 0 };

    assert(ui);
    kept.select_options = ui->select_options;
    kept.changes = ui->changes;
    kept.change_pending_widget = ui->change_pending_widget;
    kept.wrap_pool = ui->wrap_pool;
    kept.vrows = ui->vrows;
    kept.graph_items = ui->graph_items;
    return kept;
}

/* Back onto a chrome whose counts were just reset: each table is emptied to
 * the state its maker leaves it in. */
static void
dbg_tables_give(
    struct ToriRSChrome* ui,
    struct ToriRSChromeTablesKept const* kept)
{
    assert(ui);
    assert(kept);
    ui->select_options = kept->select_options;
    ui->changes = kept->changes;
    ui->change_pending_widget = kept->change_pending_widget;
    if( ui->change_pending_widget )
        memset(
            ui->change_pending_widget,
            0,
            TORIRS_CHROME_MAX_WIDGETS * sizeof(*ui->change_pending_widget));
    ui->wrap_pool = kept->wrap_pool;
    ui->vrows = kept->vrows;
    ui->graph_items = kept->graph_items;
}

void
ToriRSChrome_Init(struct ToriRSChrome* ui)
{
    /* The storage survives an Init: the owner sets its hook and capacity when
     * it makes the chrome, which may be before this runs (DevOverlay_Create,
     * then app_debug_overlay_init), and tables already made are kept and
     * reused rather than leaked. */
    struct ToriRSChromeWidget* const widgets = ui ? ui->widgets : NULL;
    struct ToriRSChromePrim* const prims = ui ? ui->prims : NULL;
    struct ToriRSChromeTablesKept const kept = dbg_tables_take(ui);
    int const widget_capacity = ui ? ui->widget_capacity : 0;
    int const prim_capacity = ui ? ui->prim_capacity : 0;
    void* (*const storage_alloc)(size_t, void*) = ui ? ui->storage_alloc : NULL;
    void (*const storage_free)(void*, void*) = ui ? ui->storage_free : NULL;
    void* const storage_user = ui ? ui->storage_user : NULL;

    assert(ui);
    memset(ui, 0, sizeof(*ui));
    ui->widgets = widgets;
    ui->prims = prims;
    dbg_tables_give(ui, &kept);
    ui->widget_capacity = widget_capacity;
    ui->prim_capacity = prim_capacity;
    ui->storage_alloc = storage_alloc;
    ui->storage_free = storage_free;
    ui->storage_user = storage_user;
    /* The reference look is the default: this chrome is the editor's face, and
     * the editor is a tool for this game. A caller that wants the flat debug
     * palette assigns `torirs_chrome_theme_default` over this -- no env read here,
     * because reading one would be this module's first dependency outside the
     * C library and the whole point of it is that it has none. */
    ui->theme = torirs_chrome_theme_osrs;
    /* Native size. Zero (the memset) would multiply every metric to nothing,
     * which draws an empty chrome that looks like a failed boot. */
    ui->scale = 1;
    ui->scale_q = TORIRS_CHROME_SCALE_Q_ONE;
    /* The page follows scale_q, on a page of no density of its own. */
    ui->page_scale_q = 0;
    ui->page_density_percent = 100;
    /* TICK, the settings page's tick/cross: the style every panel in this
     * chrome was authored against. @see enum ToriRSChromeCheckStyle. It is
     * also the memset's value, spelled out because a default nobody can find
     * in the code is a default nobody can change. */
    ui->check_style = TORIRS_CHROME_CHECK_STYLE_TICK;
    ui->focus = -1;
    ui->hover = -1;
    ui->press = -1;
    ui->activated = -1;
    ui->activated_custom = 0;
    ui->dropdown_open = -1;
    ui->colorpick_open = -1;
    ui->colorpick_drag_bar = TORIRS_CHROME_COLORBAR_NONE;
    ui->drag_panel = -1;
    ui->resize_panel = -1;
    ui->resize_child = -1;
    ui->title_press_panel = -1;
    ui->title_double = -1;
    ui->title_click = -1;
    ui->free_widget = -1;
    ui->scroll_panel = -1;
    ui->hover_close_panel = -1;
    ui->hover_popout_panel = -1;
    ui->popout_requested = -1;
    ui->hover_dock_panel = -1;
    ui->dock_requested = -1;
    ui->caret_visible = 1;
    dbg_ext_init(ui);
}

/* ---- storage --------------------------------------------------------------
 *
 * The widget slots and the display list are the chrome's two large tables
 * (~4.5 MB together at the default caps). They are made by the first widget or
 * prim and never grown -- a pointer into either stays good -- so a chrome that
 * nothing declares into costs nothing. The module still reaches nothing outside
 * the C library: the owner hands it an allocator (ToriRSChrome_SetStorage), and
 * one that does not gets calloc/free. */
static void*
dbg_storage_make(struct ToriRSChrome* ui, size_t count, size_t size)
{
    void* block;

    if( ui->storage_alloc )
    {
        block = ui->storage_alloc(count * size, ui->storage_user);
        assert(block);
        memset(block, 0, count * size);
        return block;
    }
    block = calloc(count, size); /* torimem-bare: the owner set no storage hook */
    assert(block);
    return block;
}

static void
dbg_storage_free(struct ToriRSChrome* ui, void* block)
{
    if( !block )
        return;
    if( ui->storage_free )
        ui->storage_free(block, ui->storage_user);
    else
        free(block); /* torimem-bare: as dbg_storage_make */
}

static int
dbg_widget_capacity(struct ToriRSChrome const* ui)
{
    return ui->widget_capacity > 0 ? ui->widget_capacity : TORIRS_CHROME_MAX_WIDGETS;
}

static int
dbg_prim_capacity(struct ToriRSChrome const* ui)
{
    return ui->prim_capacity > 0 ? ui->prim_capacity : TORIRS_CHROME_MAX_PRIMS;
}

/* The change journal's entries: what one full rebuild queues -- a refresh and
 * a remove for every widget slot, an open and a close for every panel, and
 * the chrome-wide kinds -- not the 8192 of a chrome at the widget cap. A
 * journal that fills anyway loses nothing: change_lost makes the next
 * executor tick snapshot. Sized once, when the first change is pushed, from
 * the capacity the owner set (ToriRSChrome_SetCapacity). */
static int
dbg_change_capacity(struct ToriRSChrome const* ui)
{
    int const cap = 2 * dbg_widget_capacity(ui) + 2 * TORIRS_CHROME_MAX_PANELS + 16;

    return cap < TORIRS_CHROME_MAX_CHANGES ? cap : TORIRS_CHROME_MAX_CHANGES;
}

void
ToriRSChrome_CopyConfig(
    struct ToriRSChrome* dst,
    struct ToriRSChrome const* src)
{
    struct ToriRSChromeWidget* widgets;
    struct ToriRSChromePrim* prims;
    struct ToriRSChromeTablesKept kept;
    int widget_capacity;
    int prim_capacity;
    void* (*storage_alloc)(size_t, void*);
    void (*storage_free)(void*, void*);
    void* storage_user;

    assert(dst);
    assert(src);
    assert(dst != src);
    widgets = dst->widgets;
    prims = dst->prims;
    kept = dbg_tables_take(dst);
    widget_capacity = dst->widget_capacity;
    prim_capacity = dst->prim_capacity;
    storage_alloc = dst->storage_alloc;
    storage_free = dst->storage_free;
    storage_user = dst->storage_user;
    *dst = *src;
    dst->widgets = widgets;
    dst->prims = prims;
    dst->widget_capacity = widget_capacity;
    dst->prim_capacity = prim_capacity;
    dst->storage_alloc = storage_alloc;
    dst->storage_free = storage_free;
    dst->storage_user = storage_user;
    dst->widget_count = 0;
    dst->free_widget = -1;
    dst->prim_count = 0;
    dst->prim_peak = 0;
    dst->overlay_prim_start = 0;
    /* The pools are dst's own and start empty: src's contents were never
     * part of a configuration. */
    dbg_tables_give(dst, &kept);
    dst->select_option_count = 0;
    dst->legacy_option_count = 0;
    dst->change_count = 0;
    dst->change_lost = 0;
    dbg_change_indexes_clear(dst);
    dst->wrap_used = 0;
    dst->graph_item_count = 0;
    dst->graph_building = -1;
    dst->graph_building_first = -1;
    if( dst->vrows )
        for( int i = 0; i < TORIRS_CHROME_VROW_POOL; i++ )
        {
            dst->vrows[i].owner = -1;
            dst->vrows[i].index = -1;
            dst->vrows[i].text[0] = '\0';
        }
}

void
ToriRSChrome_Free(struct ToriRSChrome* ui)
{
    if( !ui )
        return;
    dbg_storage_free(ui, ui->widgets);
    ui->widgets = NULL;
    dbg_storage_free(ui, ui->prims);
    ui->prims = NULL;
    dbg_storage_free(ui, ui->select_options);
    ui->select_options = NULL;
    ui->select_option_count = 0;
    dbg_storage_free(ui, ui->changes);
    ui->changes = NULL;
    ui->change_count = 0;
    dbg_storage_free(ui, ui->change_pending_widget);
    ui->change_pending_widget = NULL;
    dbg_storage_free(ui, ui->wrap_pool);
    ui->wrap_pool = NULL;
    ui->wrap_used = 0;
    dbg_storage_free(ui, ui->vrows);
    ui->vrows = NULL;
    dbg_storage_free(ui, ui->graph_items);
    ui->graph_items = NULL;
    ui->graph_item_count = 0;
    ui->widget_count = 0;
    ui->free_widget = -1;
    ui->prim_count = 0;
}

void
ToriRSChrome_SetStorage(
    struct ToriRSChrome* ui,
    void* (*alloc_fn)(size_t bytes, void* user),
    void (*free_fn)(void* block, void* user),
    void* user)
{
    assert(ui);
    assert(alloc_fn);
    assert(free_fn);
    /* What was made through the old hook must go back through it. */
    assert(!ui->widgets);
    assert(!ui->prims);
    ui->storage_alloc = alloc_fn;
    ui->storage_free = free_fn;
    ui->storage_user = user;
}

void
ToriRSChrome_Usage(
    struct ToriRSChrome const* ui,
    int* out_widgets,
    int* out_widget_capacity,
    int* out_prims,
    int* out_prim_capacity)
{
    assert(ui);
    assert(out_widgets);
    assert(out_widget_capacity);
    assert(out_prims);
    assert(out_prim_capacity);
    *out_widgets = ui->widget_count;
    *out_widget_capacity = dbg_widget_capacity(ui);
    *out_prims = ui->prim_peak;
    *out_prim_capacity = dbg_prim_capacity(ui);
}

void
ToriRSChrome_SetCapacity(
    struct ToriRSChrome* ui,
    int widgets,
    int prims)
{
    assert(ui);
    assert(widgets >= 0);
    assert(widgets <= TORIRS_CHROME_MAX_WIDGETS);
    assert(prims >= 0);
    assert(prims <= TORIRS_CHROME_MAX_PRIMS);
    assert(!ui->widgets);
    assert(!ui->prims);
    ui->widget_capacity = widgets;
    ui->prim_capacity = prims;
}

void
ToriRSChrome_Reset(struct ToriRSChrome* ui)
{
    assert(ui);
    /* Everything on screen is going away, so all of it is invalid. */
    for( int i = 0; i < ui->panel_count; i++ )
    {
        dbg_damage_add(ui, ui->panels[i].last_rect);
        /* PANEL_CLOSE invalidates its executor-side subtree without one remove
         * per row. Drop earlier queued work for the replaced panel first. */
        dbg_change_discard_panel(ui, i);
        dbg_change_push(ui, TORIRS_CHROME_CHANGE_PANEL_CLOSE, i, -1, 0, 0);
    }
    ui->panel_count = 0;
    ui->dropdown_open = -1;
    ui->dropdown_hover_row = -1;
    ui->dropdown_scroll_drag = 0;
    ui->colorpick_open = -1;
    ui->colorpick_drag_bar = TORIRS_CHROME_COLORBAR_NONE;
    ui->widget_count = 0;
    ui->select_option_count = 0;
    ui->legacy_option_count = 0;
    /* The whole array is gone, so the free list that indexed into it is too --
     * leaving it would hand out slots above the new high-water mark. */
    ui->free_widget = -1;
    ui->prim_count = 0;
    ui->overlay_prim_start = 0;
    ui->focus = -1;
    ui->hover = -1;
    ui->press = -1;
    ui->activated = -1;
    ui->activated_custom = 0;
    ui->taken_custom = 0;
    ui->drag_panel = -1;
    ui->resize_panel = -1;
    ui->resize_child = -1;
    ui->title_press_panel = -1;
    ui->title_double = -1;
    ui->title_click = -1;
    ui->scroll_panel = -1;
    ui->hover_close_panel = -1;
    ui->hover_popout_panel = -1;
    ui->popout_requested = -1;
    ui->hover_dock_panel = -1;
    ui->dock_requested = -1;
    ui->overflow = 0;
    dbg_ext_init(ui);
    ui->dirty = 1;
}

void
ToriRSChrome_SetScale(struct ToriRSChrome* ui, int scale)
{
    assert(ui);
    assert(scale >= TORIRS_CHROME_SCALE_MIN);
    assert(scale <= TORIRS_CHROME_SCALE_MAX);
    ToriRSChrome_SetScaleQ(ui, scale * TORIRS_CHROME_SCALE_Q_ONE);
}

void
ToriRSChrome_SetScaleQ(struct ToriRSChrome* ui, int q)
{
    assert(ui);
    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    if( ui->scale_q == q )
        return;
    /* Every panel is about to change size, so the boxes they occupy NOW are
     * stale as well as the ones they are about to occupy: damage the old
     * bounds before the relayout overwrites them. */
    for( int i = 0; i < ui->panel_count; i++ )
        dbg_damage_add(ui, ui->panels[i].last_rect);
    ui->scale_q = q;
    ui->scale = ToriRSChrome_ScaleTier(q);
    dbg_change_push(ui, TORIRS_CHROME_CHANGE_SCALE, -1, -1, 0, 0);
    for( int i = 0; i < ui->panel_count; i++ )
    {
        dbg_change_panel(ui, i, TORIRS_CHROME_CHANGE_PANEL_RECT);
        dbg_dirty_panel(ui, i);
    }
    /* CUSTOM heights are stored in current chrome pixels but cross the
     * executor seam in logical units. Changing the scale therefore changes
     * the value an already-mounted web control must retain even though the
     * widget's stored view_h did not move. Name those exact widgets here so a
     * steady-state Run does not have to rediscover them by scanning the tree. */
    for( int i = 0; i < ui->widget_count; i++ )
        if( ui->widgets[i].kind == TORIRS_CHROME_W_CUSTOM )
            dbg_change_widget(ui, i, TORIRS_CHROME_CHANGE_WIDGET_HEIGHT);
    ui->dirty = 1;
}

void
ToriRSChrome_SetPageScale(struct ToriRSChrome* ui, int q, int density_percent)
{
    assert(ui);
    assert(q >= TORIRS_CHROME_SCALE_Q_MIN);
    assert(q <= TORIRS_CHROME_SCALE_Q_MAX);
    assert(density_percent > 0);
    if( ui->page_scale_q == q && ui->page_density_percent == density_percent )
        return;
    ui->page_scale_q = q;
    ui->page_density_percent = density_percent;
    /* Nothing in the canvas moves: only what a DOM is told. */
    dbg_change_push(ui, TORIRS_CHROME_CHANGE_SCALE, -1, -1, 0, 0);
}

void
ToriRSChrome_SetTextSmooth(struct ToriRSChrome* ui, int smooth)
{
    assert(ui);
    smooth = smooth ? 1 : 0;
    if( ui->text_smooth == smooth )
        return;
    ui->text_smooth = smooth;
    /* No metric moves, so no panel is dirtied: a drawer reads the mode per
     * text prim, and a DOM hears it with the scale. */
    dbg_change_push(ui, TORIRS_CHROME_CHANGE_SCALE, -1, -1, 0, 0);
}

int
ToriRSChrome_TextSmooth(struct ToriRSChrome const* ui)
{
    assert(ui);
    return ui->text_smooth;
}

int
ToriRSChrome_Scale(struct ToriRSChrome const* ui)
{
    assert(ui);
    return ui->scale;
}

int
ToriRSChrome_ScaleQ(struct ToriRSChrome const* ui)
{
    assert(ui);
    return ui->scale_q;
}

int
ToriRSChrome_Px(struct ToriRSChrome const* ui, int px)
{
    assert(ui);
    return ToriRSChrome_ScalePx(ui->scale_q, px);
}

void
ToriRSChrome_SetSurface(struct ToriRSChrome* ui, int width, int height)
{
    assert(ui);
    if( ui->surface_w == width && ui->surface_h == height )
        return;
    ui->surface_w = width;
    ui->surface_h = height;
    /* Only an OPEN list is placed against it, and only its own box moves -- no
     * panel is remeasured, so this dirties the build rather than every panel
     * in it. The box the list is leaving is damaged first, for the same reason
     * a moved panel damages the box it left. */
    if( ui->dropdown_open >= 0 )
    {
        dbg_damage_add(ui, dbg_dropdown_rect(ui));
        ui->dirty = 1;
    }
}

int
ToriRSChrome_CheckBoxMetric(int style)
{
    return style == TORIRS_CHROME_CHECK_STYLE_BOX ? TORIRS_CHROME_M_BOX_SQUARE
                                                  : TORIRS_CHROME_M_BOX;
}

void
ToriRSChrome_SetCheckStyle(struct ToriRSChrome* ui, int style)
{
    assert(ui);
    if( ui->check_style == style )
        return;
    /* The same damage-then-dirty order SetScale uses, and for the same reason:
     * the two arts are different widths, so the row a checkbox sits in is a
     * different size afterwards and the box it occupied NOW is stale too. */
    for( int i = 0; i < ui->panel_count; i++ )
        dbg_damage_add(ui, ui->panels[i].last_rect);
    ui->check_style = style;
    dbg_change_push(ui, TORIRS_CHROME_CHANGE_CHECK_STYLE, -1, -1, 0, 0);
    for( int i = 0; i < ui->panel_count; i++ )
    {
        dbg_change_panel(ui, i, TORIRS_CHROME_CHANGE_PANEL_RECT);
        dbg_dirty_panel(ui, i);
    }
    ui->dirty = 1;
}

int
ToriRSChrome_CheckStyle(struct ToriRSChrome const* ui)
{
    assert(ui);
    return ui->check_style;
}

void
ToriRSChrome_SetTheme(struct ToriRSChrome* ui, struct ToriRSChromeTheme const* theme)
{
    assert(ui);
    assert(theme);
    if( memcmp(&ui->theme, theme, sizeof(*theme)) == 0 )
        return;
    ui->theme = *theme;
    for( int i = 0; i < ui->panel_count; i++ )
        dbg_dirty_panel(ui, i);
}

int
ToriRSChrome_ThemeUsesUiFonts(struct ToriRSChromeTheme const* theme)
{
    assert(theme);
    return dbg_ui_face(theme->font_row) || dbg_ui_face(theme->font_title) ||
           dbg_ui_face(theme->font_menu) || dbg_ui_face(theme->font_small) ||
           dbg_ui_face(theme->font_code) || theme->font_icon == TORIRS_CHROME_FONT_ICON;
}

/* ---- building ------------------------------------------------------------ */

int
ToriRSChrome_PanelAdd(
    struct ToriRSChrome* ui,
    int style,
    int x,
    int y,
    int fixed_w,
    char const* title)
{
    struct ToriRSChromePanel* p;
    int const handle = ui ? ui->panel_count : -1;

    assert(ui);
    if( ui->panel_count >= TORIRS_CHROME_MAX_PANELS )
    {
        if( ui )
            ui->overflow = 1;
        return -1;
    }
    p = &ui->panels[handle];
    memset(p, 0, sizeof(*p));
    p->style = style;
    p->visible = 1;
    p->x = x;
    p->y = y;
    p->fixed_w = fixed_w;
    p->first_widget = -1;
    p->last_widget = -1;
    p->attach_to = -1;
    /* -1 is "every tab": a panel with no strip must not have its rows stamped
     * onto tab 0, or adding a strip later would hide all of them at once. */
    p->build_tab = -1;
    p->dirty = 1;
    dbg_copy(p->title, TORIRS_CHROME_LABEL_MAX, title);
    ui->panel_count++;
    ui->dirty = 1;
    dbg_change_panel(ui, handle, TORIRS_CHROME_CHANGE_PANEL_ALL);
    return handle;
}

void
ToriRSChrome_PanelMove(struct ToriRSChrome* ui, int panel, int x, int y)
{
    if( !dbg_valid_panel(ui, panel) )
        return;
    if( ui->panels[panel].x == x && ui->panels[panel].y == y )
        return;
    ui->panels[panel].x = x;
    ui->panels[panel].y = y;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_PanelSetVisible(struct ToriRSChrome* ui, int panel, int visible)
{
    if( !dbg_valid_panel(ui, panel) )
        return;
    visible = visible ? 1 : 0;
    if( ui->panels[panel].visible == visible )
        return;
    ui->panels[panel].visible = visible;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_LIFECYCLE);
    dbg_dirty_panel(ui, panel);
    /* A floating window that is opened comes up in front of the other
     * floating windows: opened behind one, it reads as not having opened.
     * The same on the top layer, where what is shown late is a popup (a
     * context menu, a view menu) and belongs over the bars it was opened
     * from. Nothing on the base layer: dbg_z_raise leaves it alone. */
    if( visible )
        dbg_z_raise(ui, panel);
    /* A modal's veil covers the whole surface, so showing or hiding one
     * repaints all of it, and the keyboard follows it in. */
    if( ui->panels[panel].modal )
    {
        if( visible && ui->focus >= 0 && ui->widgets[ui->focus].panel != panel )
            dbg_focus_release(ui);
        dbg_damage_surface(ui);
    }
    /* Closing a panel makes its executor-side children implicit. Reopening is
     * therefore an effective add of every retained child, recorded here so
     * Run need not discover them with a panel/tree scan. */
    if( visible )
        for( int widget = ui->panels[panel].first_widget;
             widget >= 0;
             widget = ui->widgets[widget].next )
            dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_ADD);
}

void
ToriRSChrome_PanelSetFramed(struct ToriRSChrome* ui, int panel, int framed)
{
    assert(ui);
    if( !dbg_valid_panel(ui, panel) )
        return;
    if( ui->panels[panel].framed == (framed ? 1 : 0) )
        return;
    ui->panels[panel].framed = framed ? 1 : 0;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_PanelSetResizable(struct ToriRSChrome* ui, int panel, int resizable)
{
    if( !dbg_valid_panel(ui, panel) )
        return;
    resizable = resizable ? 1 : 0;
    if( ui->panels[panel].resizable == resizable )
        return;
    ui->panels[panel].resizable = resizable;
    /* The grip is part of the panel's chrome, so turning it on or off is a
     * relayout of that panel and nothing else. */
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_PanelSetHollow(struct ToriRSChrome* ui, int panel, int hollow)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    hollow = hollow ? 1 : 0;
    if( ui->panels[panel].hollow == hollow )
        return;
    ui->panels[panel].hollow = hollow;
    /* The body fill comes or goes: a repaint of the panel's whole box. */
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_MODE);
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_PanelSetCollapsed(struct ToriRSChrome* ui, int panel, int collapsed)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    collapsed = collapsed ? 1 : 0;
    if( ui->panels[panel].collapsed == collapsed )
        return;
    /* The box it had is gone either way: the whole of the old rect is damage. */
    dbg_damage_add(ui, ui->panels[panel].last_rect);
    ui->panels[panel].collapsed = collapsed;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

int
ToriRSChrome_PanelIsCollapsed(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return ui->panels[panel].collapsed;
}

int
ToriRSChrome_PanelCollapsedHeight(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromePanel const* p;
    struct DbgMenuLayout l;
    int edge;

    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    p = &ui->panels[panel];
    l = dbg_menu_layout(ToriRSChrome_FontLineBoxQ(ui->theme.font_title, ui->scale_q), ui->scale_q);
    edge = dbg_panel_is_framed(ui, p) ? DBG_FRAME : DBG_RULE;
    /* dbg_build_window's head_h (the header block to the separator rule) and
     * the bottom border: the two must agree, or a column laid out from this
     * number overlaps the panel built from the other. */
    return (p->title[0] ? (edge - DBG_RULE) + l.separator_y + DBG_RULE : edge) + edge;
}

/** The body box of `p` at (x, y, w, h): the same insets dbg_build_window lays
 *  the content column and the rails out with. */
static struct ToriRSChromeRect
dbg_panel_body_of(
    struct ToriRSChrome const* ui,
    struct ToriRSChromePanel const* p,
    int x,
    int y,
    int w,
    int h)
{
    struct DbgMenuLayout const l =
        dbg_menu_layout(ToriRSChrome_FontLineBoxQ(ui->theme.font_title, ui->scale_q), ui->scale_q);
    int const framed = dbg_panel_is_framed(ui, p);
    int const edge = framed ? DBG_FRAME : DBG_RULE;
    /* Unframed: the rail is drawn a pixel in from the edge (dbg_build_window),
     * so the body starts past it; the bottom rule likewise. */
    int const side = framed ? edge : 2 * DBG_RULE;
    int const head = p->title[0] ? (edge - DBG_RULE) + l.separator_y + DBG_RULE : edge;
    struct ToriRSChromeRect r;

    r.x = x + side;
    r.y = y + head;
    r.w = w - 2 * side;
    r.h = h - head - side;
    if( r.w < 0 )
        r.w = 0;
    if( r.h < 0 )
        r.h = 0;
    return r;
}

struct ToriRSChromeRect
ToriRSChrome_PanelBodyRect(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromePanel const* p;

    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    p = &ui->panels[panel];
    return dbg_panel_body_of(
        ui, p, p->x, p->y, p->fixed_w > 0 ? p->fixed_w : p->w, p->fixed_h > 0 ? p->fixed_h : p->h);
}

void
ToriRSChrome_PanelSetClosable(struct ToriRSChrome* ui, int panel, int closable)
{
    assert(ui);
    if( !dbg_valid_panel(ui, panel) )
        return;
    closable = closable ? 1 : 0;
    if( ui->panels[panel].closable == closable )
        return;
    ui->panels[panel].closable = closable;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

/**
 * Screen rect of a closable panel's Close button, or a zero rect.
 *
 * Pinned to the RIGHT end of the title bar and sized to the bar's own height,
 * so it sits where a window's close box sits and cannot land on the title text
 * -- which is left-aligned and, on this window, says which page is up.
 */
static struct ToriRSChromeRect
dbg_panel_close_box(
    struct ToriRSChrome const* ui,
    struct ToriRSChromePanel const* p,
    struct ToriRSChromeRect box)
{
    struct ToriRSChromeRect out = { 0, 0, 0, 0 };
    /* The title bar is one menu line box tall and starts at the panel's INNER
     * edge -- dbg_menu_layout's header_bar_h, and dbg_build_window's `edge`.
     * Both are read here rather than assumed, because they are what the button
     * has to be centred in: placed at a fixed 2px from the panel's outer edge
     * it sat ABOVE the bar the moment the panel wore a frame thicker than a
     * pixel, which is every framed panel now that the rail is 6. */
    int const bar_h = ToriRSChrome_FontLineBoxQ(ui->theme.font_title, ui->scale_q);
    int const side = bar_h - 2 * DBG_RULE;
    int const edge = dbg_panel_is_framed(ui, p) ? DBG_FRAME : DBG_RULE;

    assert(ui);
    assert(p);
    if( box.w <= 0 || side <= 0 )
        return out;
    out.w = side;
    out.h = side;
    out.y = box.y + edge + (bar_h - side) / 2;
    out.x = box.x + box.w - edge - DBG_CLOSE_PAD - side;
    return out;
}

static struct ToriRSChromeRect
dbg_panel_close_rect(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromeRect out = { 0, 0, 0, 0 };
    struct ToriRSChromePanel const* p;

    if( !dbg_valid_panel(ui, panel) )
        return out;
    p = &ui->panels[panel];
    if( !p->closable || !p->title[0] )
        return out;
    /* Hit off LAST_RECT, not the live x/y -- the same rule the header drag and
     * the resize grip follow. Mid-drag the panel's own fields have already
     * moved, and the button that was clicked is the one that was drawn. */
    return dbg_panel_close_box(ui, p, p->last_rect);
}

/**
 * The pieces of a panel a pointer can land on, for dbg_furniture_at: the
 * panel itself, and each piece of its furniture that is hit by its own box
 * rather than as a widget.
 */
enum DbgFurniture
{
    /** Anywhere the panel covers (dbg_panel_covers). */
    DBG_AT_PANEL = 0,
    DBG_AT_CLOSE,
    DBG_AT_POPOUT,
    DBG_AT_DOCK,
    /** The title bar of a WINDOW panel: its drag handle. */
    DBG_AT_HEADER,
    /** The resize grip of a WINDOW panel. */
    DBG_AT_GRIP,
    /** The panel's own scrollbar. */
    DBG_AT_SCROLLBAR,
    /** A docked panel's splitter band. */
    DBG_AT_SPLIT,
};

/**
 * The panel whose `kind` piece (enum DbgFurniture) is under surface point
 * (x, y) AND is not under another panel there, or -1. Defined with the
 * input code below, where every piece's box can be seen.
 *
 * THE hit test: each "which panel's X is under the pointer" question is this
 * walk, down the stacking order Build drew in (dbg_z_order), stopping at the
 * first panel that either has the piece under the point or covers the point.
 * The second half is what the eight separate walks before it lacked: each
 * asked only "is the point in some panel's Close box", in array order, so a
 * panel lying over another's title bar passed its presses through to the
 * Close box underneath.
 */
static int
dbg_furniture_at(struct ToriRSChrome const* ui, int kind, int x, int y);

/** Panel whose Close button is under the point, or -1. */
static int
dbg_panel_close_at(struct ToriRSChrome const* ui, int x, int y)
{
    return dbg_furniture_at(ui, DBG_AT_CLOSE, x, y);
}

void
ToriRSChrome_PanelSetPoppable(struct ToriRSChrome* ui, int panel, int poppable)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    poppable = poppable ? 1 : 0;
    if( ui->panels[panel].poppable == poppable )
        return;
    ui->panels[panel].poppable = poppable;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

int
ToriRSChrome_TakePopOut(struct ToriRSChrome* ui)
{
    int panel;

    assert(ui);
    panel = ui->popout_requested;
    ui->popout_requested = -1;
    return panel;
}

/**
 * The Pop out button's box: the Close box's size, one box and one pad to its
 * left when the panel has a Close, in the Close's place when it has none.
 * Derived from dbg_panel_close_box so the two can never overlap or drift.
 */
static struct ToriRSChromeRect
dbg_panel_popout_box(
    struct ToriRSChrome const* ui,
    struct ToriRSChromePanel const* p,
    struct ToriRSChromeRect box)
{
    struct ToriRSChromeRect out = dbg_panel_close_box(ui, p, box);

    if( out.w > 0 && p->closable )
        out.x -= out.w + DBG_CLOSE_PAD;
    return out;
}

static struct ToriRSChromeRect
dbg_panel_popout_rect(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromeRect out = { 0, 0, 0, 0 };
    struct ToriRSChromePanel const* p;

    if( !dbg_valid_panel(ui, panel) )
        return out;
    p = &ui->panels[panel];
    if( !p->poppable || !p->title[0] )
        return out;
    return dbg_panel_popout_box(ui, p, p->last_rect);
}

/** Panel whose Pop out button is under the point, or -1. */
static int
dbg_panel_popout_at(struct ToriRSChrome const* ui, int x, int y)
{
    return dbg_furniture_at(ui, DBG_AT_POPOUT, x, y);
}

struct ToriRSChromeRect
ToriRSChrome_PanelCloseRect(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return dbg_panel_close_rect(ui, panel);
}

struct ToriRSChromeRect
ToriRSChrome_PanelPopOutRect(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return dbg_panel_popout_rect(ui, panel);
}

void
ToriRSChrome_PanelSetDockable(struct ToriRSChrome* ui, int panel, int dockable)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    dockable = dockable ? 1 : 0;
    if( ui->panels[panel].dockable == dockable )
        return;
    ui->panels[panel].dockable = dockable;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

int
ToriRSChrome_TakeDock(struct ToriRSChrome* ui)
{
    int panel;

    assert(ui);
    panel = ui->dock_requested;
    ui->dock_requested = -1;
    return panel;
}

/**
 * The Dock button's box: the Close box's size, one box and one pad left of
 * the Pop out when there is one, else of the Close, else in the Close's
 * place. Derived from the two boxes it sits beside so none can overlap.
 */
static struct ToriRSChromeRect
dbg_panel_dock_box(
    struct ToriRSChrome const* ui,
    struct ToriRSChromePanel const* p,
    struct ToriRSChromeRect box)
{
    struct ToriRSChromeRect out = p->poppable ? dbg_panel_popout_box(ui, p, box) : dbg_panel_close_box(ui, p, box);

    if( out.w > 0 && (p->poppable || p->closable) )
        out.x -= out.w + DBG_CLOSE_PAD;
    return out;
}

static struct ToriRSChromeRect
dbg_panel_dock_rect(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromeRect out = { 0, 0, 0, 0 };
    struct ToriRSChromePanel const* p;

    if( !dbg_valid_panel(ui, panel) )
        return out;
    p = &ui->panels[panel];
    if( !p->dockable || !p->title[0] )
        return out;
    return dbg_panel_dock_box(ui, p, p->last_rect);
}

/** Panel whose Dock button is under the point, or -1. */
static int
dbg_panel_dock_at(struct ToriRSChrome const* ui, int x, int y)
{
    return dbg_furniture_at(ui, DBG_AT_DOCK, x, y);
}

struct ToriRSChromeRect
ToriRSChrome_PanelDockRect(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    assert(dbg_valid_panel(ui, panel));
    return dbg_panel_dock_rect(ui, panel);
}

void
ToriRSChrome_PanelSetFixedWidth(struct ToriRSChrome* ui, int panel, int width)
{
    if( !dbg_valid_panel(ui, panel) )
        return;
    if( width < 0 )
        width = 0;
    if( ui->panels[panel].fixed_w == width )
        return;
    /* The box it occupies now is about to be vacated on one side or the
     * other, so it is stale either way. */
    dbg_damage_add(ui, ui->panels[panel].last_rect);
    ui->panels[panel].fixed_w = width;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_PanelSetFixedHeight(struct ToriRSChrome* ui, int panel, int height)
{
    if( !dbg_valid_panel(ui, panel) )
        return;
    if( height < 0 )
        height = 0;
    if( ui->panels[panel].fixed_h == height )
        return;
    dbg_damage_add(ui, ui->panels[panel].last_rect);
    ui->panels[panel].fixed_h = height;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

struct ToriRSChromeRect
ToriRSChrome_PanelRect(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromeRect none = { 0, 0, 0, 0 };
    if( !dbg_valid_panel(ui, panel) )
        return none;
    return ui->panels[panel].last_rect;
}

static int
dbg_widget_add(struct ToriRSChrome* ui, int panel, int kind)
{
    struct ToriRSChromeWidget* w;
    int handle;

    if( !dbg_valid_panel(ui, panel) )
        return -1;
    /* A recycled slot before a fresh one, so a panel rebuilt every frame stays
     * inside the array instead of walking the high-water mark up to the cap. */
    if( ui->free_widget >= 0 )
    {
        handle = ui->free_widget;
        ui->free_widget = ui->widgets[handle].next;
    }
    else if( ui->widget_count < dbg_widget_capacity(ui) )
    {
        if( !ui->widgets )
        {
            ui->widgets = dbg_storage_make(
                ui, (size_t)dbg_widget_capacity(ui), sizeof(*ui->widgets));
            /* Indexed by handle, as the widgets are. */
            ui->change_pending_widget = dbg_storage_make(
                ui, TORIRS_CHROME_MAX_WIDGETS, sizeof(*ui->change_pending_widget));
        }
        handle = ui->widget_count++;
    }
    else
    {
        ui->overflow = 1;
        return -1;
    }
    w = &ui->widgets[handle];
    memset(w, 0, sizeof(*w));
    w->kind = kind;
    w->panel = panel;
    w->next = -1;
    w->structured_option_first = -1;
    w->vrow_first = -1;
    w->graph_first = -1;
    w->tab = ui->panels[panel].build_tab;
    /* Distinct for the life of the instance -- see ToriRSChromeWidget::serial. */
    w->serial = ++ui->next_serial;

    if( ui->panels[panel].first_widget < 0 )
        ui->panels[panel].first_widget = handle;
    else
        ui->widgets[ui->panels[panel].last_widget].next = handle;
    ui->panels[panel].last_widget = handle;

    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
    dbg_change_widget(ui, handle, TORIRS_CHROME_CHANGE_WIDGET_ADD);
    return handle;
}

/** Drop every latch that names `widget`, so nothing outlives its target. */
static void
dbg_widget_forget(struct ToriRSChrome* ui, int widget)
{
    dbg_ext_forget(ui, widget);
    if( ui->focus == widget )
    {
        ui->focus = -1;
        /* The selection was in the field that is going away. */
        ui->select_all = 0;
    }
    if( ui->field_press_widget == widget )
        ui->field_press_widget = -1;
    if( ui->hover == widget )
        ui->hover = -1;
    if( ui->press == widget )
        ui->press = -1;
    if( ui->activated == widget )
    {
        ui->activated = -1;
        ui->activated_custom = 0;
    }
    if( ui->dropdown_open == widget )
    {
        ui->dropdown_open = -1;
        ui->dropdown_hover_row = -1;
        ui->dropdown_scroll_drag = 0;
    }
    if( ui->colorpick_open == widget )
    {
        ui->colorpick_open = -1;
        ui->colorpick_drag_bar = TORIRS_CHROME_COLORBAR_NONE;
        ui->widgets[widget].checked = 0;
    }
}

void
ToriRSChrome_WidgetRemove(struct ToriRSChrome* ui, int widget)
{
    struct ToriRSChromePanel* p;
    int prev;

    assert(ui);
    if( !dbg_valid_widget(ui, widget) )
        return;
    p = &ui->panels[ui->widgets[widget].panel];
    dbg_change_widget_remove(ui, widget);
    dbg_legacy_options_release(ui, widget);
    if( ui->widgets[widget].structured_options )
        (void)dbg_structured_options_replace(ui, widget, NULL, 0);

    /* Unlink from the panel's singly-linked row list. A walk rather than a back
     * pointer: rebuilds clear whole panels at a time (which never walks), and a
     * second link to keep in step is a second link to get wrong. */
    if( p->first_widget == widget )
    {
        p->first_widget = ui->widgets[widget].next;
    }
    else
    {
        for( prev = p->first_widget; prev >= 0; prev = ui->widgets[prev].next )
            if( ui->widgets[prev].next == widget )
            {
                ui->widgets[prev].next = ui->widgets[widget].next;
                break;
            }
    }
    if( p->last_widget == widget )
    {
        int last = -1;
        for( prev = p->first_widget; prev >= 0; prev = ui->widgets[prev].next )
            last = prev;
        p->last_widget = last;
    }

    dbg_widget_forget(ui, widget);
    dbg_change_panel(ui, ui->widgets[widget].panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, ui->widgets[widget].panel);

    memset(&ui->widgets[widget], 0, sizeof(ui->widgets[widget]));
    ui->widgets[widget].kind = TORIRS_CHROME_W_FREE;
    ui->widgets[widget].next = ui->free_widget;
    ui->free_widget = widget;
}

int
ToriRSChrome_WidgetPrev(struct ToriRSChrome const* ui, int widget)
{
    struct ToriRSChromePanel const* p;

    assert(ui);
    if( !dbg_valid_widget(ui, widget) )
        return -1;
    p = &ui->panels[ui->widgets[widget].panel];
    for( int at = p->first_widget; at >= 0; at = ui->widgets[at].next )
        if( ui->widgets[at].next == widget )
            return at;
    return -1;
}

void
ToriRSChrome_WidgetMoveAfter(struct ToriRSChrome* ui, int widget, int after)
{
    struct ToriRSChromePanel* p;

    assert(ui);
    if( !dbg_valid_widget(ui, widget) || widget == after )
        return;
    if( after >= 0 &&
        (!dbg_valid_widget(ui, after) ||
         ui->widgets[after].panel != ui->widgets[widget].panel) )
        return;
    p = &ui->panels[ui->widgets[widget].panel];

    /* Unlink, exactly as a removal does -- a walk rather than a back pointer,
     * for the reason stated on ToriRSChrome_WidgetRemove. */
    if( p->first_widget == widget )
    {
        p->first_widget = ui->widgets[widget].next;
    }
    else
    {
        for( int prev = p->first_widget; prev >= 0; prev = ui->widgets[prev].next )
            if( ui->widgets[prev].next == widget )
            {
                ui->widgets[prev].next = ui->widgets[widget].next;
                break;
            }
    }
    if( p->last_widget == widget )
    {
        int last = -1;
        for( int at = p->first_widget; at >= 0; at = ui->widgets[at].next )
            last = at;
        p->last_widget = last;
    }

    if( after < 0 )
    {
        ui->widgets[widget].next = p->first_widget;
        p->first_widget = widget;
    }
    else
    {
        ui->widgets[widget].next = ui->widgets[after].next;
        ui->widgets[after].next = widget;
    }
    if( ui->widgets[widget].next < 0 )
        p->last_widget = widget;
    if( p->last_widget < 0 )
        p->last_widget = widget;

    /* The panel's SHAPE moved, not any widget's properties: the executors read
     * order off this list and lay out from the top. */
    dbg_change_panel(ui, ui->widgets[widget].panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, ui->widgets[widget].panel);
}

void
ToriRSChrome_PanelClearWidgets(struct ToriRSChrome* ui, int panel)
{
    int widget;

    assert(ui);
    if( !dbg_valid_panel(ui, panel) )
        return;

    widget = ui->panels[panel].first_widget;
    while( widget >= 0 )
    {
        int const next = ui->widgets[widget].next;
        dbg_change_widget_remove(ui, widget);
        dbg_widget_forget(ui, widget);
        dbg_legacy_options_release(ui, widget);
        if( ui->widgets[widget].structured_options )
            (void)dbg_structured_options_replace(ui, widget, NULL, 0);
        memset(&ui->widgets[widget], 0, sizeof(ui->widgets[widget]));
        ui->widgets[widget].kind = TORIRS_CHROME_W_FREE;
        ui->widgets[widget].next = ui->free_widget;
        ui->free_widget = widget;
        widget = next;
    }
    ui->panels[panel].first_widget = -1;
    ui->panels[panel].last_widget = -1;
    /* The panel is about to be rebuilt from the top, so the builder's tab
     * stamp goes back to "every tab" rather than whatever the last run left. */
    ui->panels[panel].build_tab = -1;
    ui->panels[panel].scroll_y = 0;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

int
ToriRSChrome_Label(struct ToriRSChrome* ui, int panel, char const* text)
{
    return ToriRSChrome_LabelColored(ui, panel, text, 0);
}

int
ToriRSChrome_ModelView(struct ToriRSChrome* ui, int panel, int w, int h)
{
    int const handle = dbg_widget_add(ui, panel, TORIRS_CHROME_W_MODELVIEW);
    if( handle < 0 )
        return -1;
    ui->widgets[handle].view_w = w > 0 ? w : 64;
    ui->widgets[handle].view_h = h > 0 ? h : 64;
    ui->widgets[handle].view_scene_id = 0;
    ui->widgets[handle].view_sprite_w = 0;
    ui->widgets[handle].view_sprite_h = 0;
    return handle;
}

void
ToriRSChrome_ModelViewSet(struct ToriRSChrome* ui, int widget, int scene_sprite_id)
{
    assert(ui);
    if( !dbg_valid_widget(ui, widget) )
        return;
    if( ui->widgets[widget].view_scene_id == scene_sprite_id && ui->widgets[widget].view_sprite_w == 0 )
        return;
    ui->widgets[widget].view_scene_id = scene_sprite_id;
    ui->widgets[widget].view_sprite_w = 0;
    ui->widgets[widget].view_sprite_h = 0;
    dbg_dirty_widget_paint(ui, widget);
}

void
ToriRSChrome_ModelViewSetSprite(
    struct ToriRSChrome* ui,
    int widget,
    int scene_sprite_id,
    int sprite_w,
    int sprite_h)
{
    struct ToriRSChromeWidget* w;

    assert(ui);
    assert(dbg_valid_widget(ui, widget));
    assert(sprite_w > 0);
    assert(sprite_h > 0);
    w = &ui->widgets[widget];
    assert(w->kind == TORIRS_CHROME_W_MODELVIEW);
    if( w->view_scene_id == scene_sprite_id && w->view_sprite_w == sprite_w && w->view_sprite_h == sprite_h )
        return;
    w->view_scene_id = scene_sprite_id;
    w->view_sprite_w = sprite_w;
    w->view_sprite_h = sprite_h;
    dbg_dirty_widget_paint(ui, widget);
}

void
ToriRSChrome_ModelViewSetBox(struct ToriRSChrome* ui, int widget, int box_w, int box_h)
{
    struct ToriRSChromeWidget* w;
    int view_w;
    int view_h;

    assert(ui);
    assert(dbg_valid_widget(ui, widget));
    w = &ui->widgets[widget];
    assert(w->kind == TORIRS_CHROME_W_MODELVIEW);
    view_w = box_w - 2 * DBG_RULE;
    view_h = box_h - 2 * DBG_RULE;
    if( view_w < 16 )
        view_w = 16;
    if( view_h < 16 )
        view_h = 16;
    if( w->view_w == view_w && w->view_h == view_h )
        return;
    w->view_w = view_w;
    w->view_h = view_h;
    /* Structural, as ToriRSChrome_SetCustomHeight: the rows below move. */
    dbg_change_widget_layout(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_HEIGHT);
    dbg_dirty_widget(ui, widget);
}

int
ToriRSChrome_ModelViewBox(
    struct ToriRSChrome const* ui,
    int widget,
    int* out_box_w,
    int* out_box_h,
    int* out_well_w,
    int* out_well_h)
{
    struct ToriRSChromeWidget const* w;

    assert(ui);
    assert(out_box_w);
    assert(out_box_h);
    assert(out_well_w);
    assert(out_well_h);
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].kind != TORIRS_CHROME_W_MODELVIEW )
        return 0;
    w = &ui->widgets[widget];
    *out_well_w = w->view_w;
    *out_well_h = w->view_h;
    *out_box_w = w->view_w + 2 * DBG_RULE;
    *out_box_h = w->view_h + 2 * DBG_RULE;
    return 1;
}



int
ToriRSChrome_LabelColored(struct ToriRSChrome* ui, int panel, char const* text, uint32_t color)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_LABEL);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, text);
    ui->widgets[h].color = color;
    return h;
}

static int
dbg_semantic_label(
    struct ToriRSChrome* ui,
    int panel,
    int style,
    char const* label,
    char const* text,
    uint32_t color)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_LABEL);

    assert(style >= TORIRS_CHROME_LABEL_PLAIN);
    assert(style < TORIRS_CHROME_LABEL_STYLE_COUNT);
    if( h < 0 )
        return -1;
    ui->widgets[h].label_style = style;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label ? label : "");
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, text ? text : "");
    ui->widgets[h].color = color;
    return h;
}

int
ToriRSChrome_Heading(struct ToriRSChrome* ui, int panel, char const* text)
{
    return dbg_semantic_label(
        ui, panel, TORIRS_CHROME_LABEL_HEADING, "", text, 0);
}

int
ToriRSChrome_Paragraph(struct ToriRSChrome* ui, int panel, char const* text)
{
    return dbg_semantic_label(
        ui, panel, TORIRS_CHROME_LABEL_PARAGRAPH, "", text, 0);
}

int
ToriRSChrome_KeyValue(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* value)
{
    return dbg_semantic_label(
        ui, panel, TORIRS_CHROME_LABEL_KEY_VALUE, label, value, 0);
}

int
ToriRSChrome_Progress(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* detail,
    int percent)
{
    int const h = dbg_semantic_label(
        ui, panel, TORIRS_CHROME_LABEL_PROGRESS, label, detail, 0);

    if( h < 0 )
        return -1;
    if( percent < 0 )
        percent = 0;
    if( percent > 100 )
        percent = 100;
    ui->widgets[h].selected = percent;
    return h;
}

int
ToriRSChrome_Error(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* detail)
{
    return dbg_semantic_label(
        ui, panel, TORIRS_CHROME_LABEL_ERROR, label, detail, 0);
}

int
ToriRSChrome_Checkbox(struct ToriRSChrome* ui, int panel, char const* label, int checked)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_CHECKBOX);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    ui->widgets[h].checked = checked ? 1 : 0;
    return h;
}

int
ToriRSChrome_ListRow(
    struct ToriRSChrome* ui, int panel, char const* label, int checked, int has_action)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_LISTROW);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    ui->widgets[h].checked = checked ? 1 : 0;
    ui->widgets[h].row_action = has_action ? 1 : 0;
    return h;
}

int
ToriRSChrome_ListRowLocked(struct ToriRSChrome* ui, int panel, char const* label)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_LISTROW);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    /* A locked row is always an action row: with no switch, opening the page
     * is the only thing it can do, and a row that does nothing at all is not
     * worth a line. */
    ui->widgets[h].row_action = 1;
    ui->widgets[h].row_locked = 1;
    return h;
}

int
ToriRSChrome_ActionRow(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* summary)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_LISTROW);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, summary);
    /* LOCKED without the management ACTION well is the executor's semantic
     * navigation shape. It becomes one native button in the browser, while
     * row_locked still makes the in-canvas fallback's whole row the target. */
    ui->widgets[h].row_action = 0;
    ui->widgets[h].row_locked = 1;
    return h;
}

int
ToriRSChrome_TextInput(struct ToriRSChrome* ui, int panel, char const* label, char const* text)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_TEXTINPUT);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, text);
    ui->widgets[h].caret = (int)strlen(ui->widgets[h].text);
    return h;
}

int
ToriRSChrome_TextArea(
    struct ToriRSChrome* ui, int panel, char const* label, char const* text, int rows)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_TEXTAREA);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, text);
    /* Clamped rather than asserted: `rows` reaches here from a plugin
     * manifest, and a manifest asking for eighty lines is a value to bound,
     * not a contract this module wrote. 0 means "the authored default", which
     * is what a caller with no opinion passes. */
    if( rows > TORIRS_CHROME_M_TEXTAREA_ROWS_MAX )
        rows = TORIRS_CHROME_M_TEXTAREA_ROWS_MAX;
    ui->widgets[h].rows = rows > 0 ? rows : TORIRS_CHROME_M_TEXTAREA_ROWS;
    /* At the END, as a text input opens: an edit continues a value rather than
     * replacing it, and a caret parked at 0 means the first keystroke goes in
     * front of everything already there. */
    ui->widgets[h].caret = (int)strlen(ui->widgets[h].text);
    return h;
}

/** The one clamp, so adding a well and resizing one cannot disagree. */
static int
dbg_custom_height(struct ToriRSChrome const* ui, int height)
{
    int const min_h = DBG_PX(TORIRS_CHROME_M_CUSTOM_H_MIN);
    int const max_h = DBG_PX(TORIRS_CHROME_M_CUSTOM_H_MAX);

    if( height <= 0 )
        height = DBG_PX(TORIRS_CHROME_M_CUSTOM_H);
    if( height < min_h )
        height = min_h;
    if( height > max_h )
        height = max_h;
    return height;
}

int
ToriRSChrome_Custom(struct ToriRSChrome* ui, int panel, char const* label, int height)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_CUSTOM);

    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    ui->widgets[h].view_h = dbg_custom_height(ui, height);
    return h;
}

void
ToriRSChrome_SetCustomHeight(struct ToriRSChrome* ui, int widget, int height)
{
    struct ToriRSChromeWidget* w;

    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    if( w->kind != TORIRS_CHROME_W_CUSTOM && w->kind != TORIRS_CHROME_W_GRAPH )
        return;
    height = dbg_custom_height(ui, height);
    /* Compare-then-set, as everywhere else in retained mode: a page that
     * restates the same height every refresh does no work. */
    if( w->view_h == height )
        return;
    w->view_h = height;
    dbg_change_widget_layout(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_HEIGHT);
    /* A structural dirty, not a paint one: everything below this well moves.
     * That is a RELAYOUT of a page whose widgets all survive -- which is the
     * whole reason this exists instead of the page being declared again. */
    dbg_dirty_widget(ui, widget);
}

int
ToriRSChrome_CustomRegion(
    struct ToriRSChrome const* ui,
    int widget,
    struct ToriRSChromeRect* out_region,
    struct ToriRSChromeRect* out_clip)
{
    struct ToriRSChromeRect none = { 0, 0, 0, 0 };
    struct ToriRSChromeWidget const* w;

    if( out_region )
        *out_region = none;
    if( out_clip )
        *out_clip = none;
    if( !dbg_valid_widget(ui, widget) ||
        ui->widgets[widget].kind != TORIRS_CHROME_W_CUSTOM )
        return 0;
    w = &ui->widgets[widget];
    /* A hidden well (a plugin page's collapsed one) has no region: the
     * layout skipped it, so its box is whatever it was last shown at. */
    if( w->hidden || w->w <= 2 * DBG_RULE || w->view_h <= 0 ||
        w->custom_clip_w <= 0 || w->custom_clip_h <= 0 )
        return 0;
    if( out_region )
    {
        out_region->x = w->x + DBG_RULE;
        out_region->y = w->y + (w->label[0] ? DBG_ROW_H : 0) + DBG_RULE;
        out_region->w = w->w - 2 * DBG_RULE;
        out_region->h = w->view_h;
    }
    if( out_clip )
    {
        out_clip->x = w->custom_clip_x;
        out_clip->y = w->custom_clip_y;
        out_clip->w = w->custom_clip_w;
        out_clip->h = w->custom_clip_h;
    }
    return 1;
}

static int
dbg_custom_latch(
    struct ToriRSChrome* ui, int widget, int local_x, int local_y, int secondary)
{
    struct ToriRSChromeWidget const* w;
    int scale;
    int width;
    int height;

    assert(ui);
    if( !dbg_valid_widget(ui, widget) ||
        ui->widgets[widget].kind != TORIRS_CHROME_W_CUSTOM )
        return 0;
    w = &ui->widgets[widget];
    scale = ui->scale_q;
    /* content_w, not w: a well scrolled out of this model's window is still
     * the page's well to a presenter that scrolls the page itself. */
    width = ToriRSChrome_UnscalePx(
        scale, (w->content_w > w->w ? w->content_w : w->w) - 2 * DBG_RULE);
    height = ToriRSChrome_UnscalePx(scale, w->view_h);
    if( local_x < 0 || local_y < 0 || local_x >= width || local_y >= height )
        return 0;
    ui->activated = widget;
    ui->activated_action = 0;
    ui->activated_custom = 1;
    /* The button, and nothing else about the event, is what these two verbs
     * differ by -- so they are one body with a flag rather than two that
     * would drift apart at the next bounds fix. */
    ui->activated_menu = secondary;
    ui->activated_x = local_x;
    ui->activated_y = local_y;
    ui->activated_selection_generation = 0;
    ui->activated_widget_serial = 0;
    return 1;
}

int
ToriRSChrome_CustomActivate(
    struct ToriRSChrome* ui, int widget, int local_x, int local_y)
{
    return dbg_custom_latch(ui, widget, local_x, local_y, 0);
}

int
ToriRSChrome_CustomMenu(
    struct ToriRSChrome* ui, int widget, int local_x, int local_y)
{
    return dbg_custom_latch(ui, widget, local_x, local_y, 1);
}

int
ToriRSChrome_SecondaryClick(struct ToriRSChrome* ui, int x, int y)
{
    struct ToriRSChromeRect region;
    struct ToriRSChromeRect clip;
    int scale;
    int hit;

    assert(ui);
    /* A popup is modal to the pointer: a secondary click while a list or a
     * picker is up belongs to dismissing it, not to whatever is underneath.
     * For a list it now DOES that (2026-11-09): outside the list it closes it
     * and is the chrome's for the frame, the way the primary press that
     * dismisses is, so no context menu opens in the view behind a menu being
     * shut; inside the list it is the list's and does nothing. The secondary
     * button has no release half here, so the latch starts where a primary
     * click's ends. */
    if( ui->dropdown_open >= 0 )
    {
        if( !dbg_point_in_rect(x, y, dbg_dropdown_rect(ui)) )
        {
            dbg_dropdown_close(ui);
            ui->dismiss_press = 2;
        }
        return 1;
    }
    if( ui->colorpick_open >= 0 )
        return 0;
    if( dbg_modal_blocks(ui, x, y) )
        return 1;
    if( dbg_ext_secondary(ui, x, y) )
        return 1;
    hit = ToriRSChrome_HitTest(ui, x, y);
    if( hit < 0 || ui->widgets[hit].kind != TORIRS_CHROME_W_CUSTOM )
        return 0;
    scale = ui->scale_q;
    if( !ToriRSChrome_CustomRegion(ui, hit, &region, &clip) ||
        !dbg_point_in_rect(x, y, clip) )
        return 0;
    return ToriRSChrome_CustomMenu(
        ui, hit, ToriRSChrome_UnscalePx(scale, x - region.x),
        ToriRSChrome_UnscalePx(scale, y - region.y));
}

void
ToriRSChrome_WidgetInvalidate(struct ToriRSChrome* ui, int widget)
{
    assert(ui);
    if( dbg_valid_widget(ui, widget) )
        dbg_dirty_widget_paint(ui, widget);
}

void
ToriRSChrome_WidgetSetIntentSerial(
    struct ToriRSChrome* ui, int widget, uint32_t serial)
{
    assert(ui);
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].intent_serial == serial )
        return;
    ui->widgets[widget].intent_serial = serial;
    dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_IDENTITY);
    dbg_dirty_widget(ui, widget);
}

/* ---- the colour picker's model half -------------------------------------- */

/** Rewrite the field to the hex of the value it now holds. The value is the
 *  truth and the text is its rendering, so this runs on every set -- including
 *  the one that follows a typed hex, which is how a colour that quantised
 *  shows the user the entry it actually landed on. */
static void
dbg_colorpick_write_text(struct ToriRSChromeWidget* w)
{
    uint32_t const rgb = ToriRSChrome_Hsl16ToRgb(w->selected);
    static char const HEX[] = "0123456789ABCDEF";
    char out[8];

    out[0] = '#';
    for( int i = 0; i < 6; i++ )
        out[1 + i] = HEX[(rgb >> (20 - 4 * i)) & 0xF];
    out[7] = '\0';
    memcpy(w->text, out, sizeof(out));
    w->caret = 7;
}

int
ToriRSChrome_ColorPick(struct ToriRSChrome* ui, int panel, char const* label, int hsl16)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_COLORPICK);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    ui->widgets[h].selected = hsl16 & 0xFFFF;
    dbg_colorpick_write_text(&ui->widgets[h]);
    return h;
}

int
ToriRSChrome_ColorPickValue(struct ToriRSChrome const* ui, int widget)
{
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].kind != TORIRS_CHROME_W_COLORPICK )
        return -1;
    return ui->widgets[widget].selected;
}

void
ToriRSChrome_ColorPickSet(struct ToriRSChrome* ui, int widget, int hsl16)
{
    struct ToriRSChromeWidget* w;

    assert(ui);
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].kind != TORIRS_CHROME_W_COLORPICK )
        return;
    w = &ui->widgets[widget];
    hsl16 &= 0xFFFF;
    if( w->selected == hsl16 )
        return;
    w->selected = hsl16;
    dbg_colorpick_write_text(w);
    dbg_change_widget(
        ui,
        widget,
        TORIRS_CHROME_CHANGE_WIDGET_TEXT |
            TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
    dbg_dirty_widget(ui, widget);
}

int
ToriRSChrome_ColorPickCommitText(struct ToriRSChrome* ui, int widget)
{
    struct ToriRSChromeWidget* w;
    uint32_t rgb = 0;
    int hsl;

    assert(ui);
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].kind != TORIRS_CHROME_W_COLORPICK )
        return 0;
    w = &ui->widgets[widget];
    if( !ToriRSChrome_ParseHexRgb(w->text, &rgb) )
    {
        /* Not a colour. The VALUE is untouched and the text is put back to it,
         * because a field left holding "#00FF" would show one thing while the
         * swatch beside it showed another -- and the next Save would write the
         * half-typed string into the config. */
        dbg_colorpick_write_text(w);
        dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_TEXT);
        dbg_dirty_widget(ui, widget);
        return 0;
    }
    /* NEAREST, not the reference quantiser: a typed hex should land on the
     * palette entry that looks most like it, and -- because the field is
     * re-read from the store on every open -- the mapping has to be one a
     * colour survives. @see ToriRSChrome_Hsl16NearestRgb. */
    hsl = ToriRSChrome_Hsl16NearestRgb(rgb);
    /* The text is rewritten even when the value did not move: the user may
     * have typed a hex that quantises onto the entry already showing, and
     * leaving their spelling in the field would say it was accepted verbatim. */
    if( w->selected == hsl )
    {
        dbg_colorpick_write_text(w);
        dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_TEXT);
        dbg_dirty_widget(ui, widget);
        return 0;
    }
    w->selected = hsl;
    dbg_colorpick_write_text(w);
    dbg_change_widget(
        ui,
        widget,
        TORIRS_CHROME_CHANGE_WIDGET_TEXT |
            TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
    dbg_dirty_widget(ui, widget);
    return 1;
}

int
ToriRSChrome_ColorPickIsOpen(struct ToriRSChrome const* ui, int widget)
{
    assert(ui);
    return ui->colorpick_open >= 0 && ui->colorpick_open == widget;
}

void
ToriRSChrome_ColorPickSetOpen(struct ToriRSChrome* ui, int widget, int open)
{
    assert(ui);
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].kind != TORIRS_CHROME_W_COLORPICK )
        return;
    if( open )
    {
        if( ui->colorpick_open == widget )
            return;
        /* Only one thing floats over the chrome at a time -- see the note on
         * colorpick_open for why that is enforced here rather than by sharing
         * a latch with the dropdown. */
        if( ui->dropdown_open >= 0 )
            dbg_dropdown_close(ui);
        if( ui->colorpick_open >= 0 )
        {
            ui->widgets[ui->colorpick_open].checked = 0;
            dbg_change_widget(
                ui,
                ui->colorpick_open,
                TORIRS_CHROME_CHANGE_WIDGET_CHECKED);
            dbg_dirty_widget(ui, ui->colorpick_open);
        }
        ui->colorpick_open = widget;
        ui->colorpick_drag_bar = TORIRS_CHROME_COLORBAR_NONE;
        /* Mirrored onto the widget's own `checked` rather than left in the
         * instance-wide latch alone, because that setter records the existing
         * WIDGET_CHECKED command. A web executor draws its own DOM bars and
         * cannot use the model's popup primitives, so "is this picker open"
         * has to cross the seam through that retained property. */
        ui->widgets[widget].checked = 1;
        dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_CHECKED);
        dbg_dirty_widget(ui, widget);
        return;
    }
    if( ui->colorpick_open != widget )
        return;
    ui->colorpick_open = -1;
    ui->colorpick_drag_bar = TORIRS_CHROME_COLORBAR_NONE;
    ui->widgets[widget].checked = 0;
    dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_CHECKED);
    dbg_dirty_widget(ui, widget);
}

int
ToriRSChrome_FocusWidget(struct ToriRSChrome* ui, int widget, int caret)
{
    int const old = ui ? ui->focus : -1;
    struct ToriRSChromeWidget* w = NULL;
    int caret_changed = 0;

    assert(ui);
    if( widget < -1 || (widget >= 0 && !dbg_valid_widget(ui, widget)) )
        return 0;
    if( widget >= 0 )
    {
        w = &ui->widgets[widget];
        if( w->kind == TORIRS_CHROME_W_TEXTINPUT ||
            w->kind == TORIRS_CHROME_W_TEXTAREA ||
            w->kind == TORIRS_CHROME_W_COLORPICK )
        {
            int const length = (int)strlen(w->text);
            if( caret < 0 )
                caret = 0;
            if( caret > length )
                caret = length;
            caret_changed = w->caret != caret;
        }
        else
            caret = w->caret;
    }
    if( old == widget && !caret_changed )
        return 0;

    /* The focus left, or the caret was put somewhere: either way the content
     * is no longer "all selected". Both rows are repainted below. */
    ui->select_all = 0;
    if( old != widget )
    {
        dbg_change_widget(ui, old, TORIRS_CHROME_CHANGE_WIDGET_FOCUS);
        dbg_dirty_widget_paint(ui, old);
    }
    ui->focus = widget;
    if( w )
    {
        w->caret = caret;
        if( w->kind == TORIRS_CHROME_W_TEXTAREA )
            dbg_textarea_scroll_to_caret(ui, w);
        dbg_change_widget(
            ui,
            widget,
            TORIRS_CHROME_CHANGE_WIDGET_FOCUS |
                TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
        dbg_dirty_widget_paint(ui, widget);
    }
    return 1;
}

/**
 * Drop the focus, committing whatever the field was holding.
 *
 * A colour field is the one widget whose TEXT is not its value -- the hex is a
 * rendering of a palette entry -- so a hex typed and then abandoned by
 * clicking elsewhere has to be resolved somewhere. Doing it here rather than
 * per keystroke is what stops the swatch flickering through six wrong colours
 * while the user types the right one; doing it at all is what stops a field
 * reading "#123456" beside a swatch that is still the old colour.
 *
 * Every other kind is unaffected: a text input's text IS its value, so
 * releasing its focus has nothing to settle.
 */
static void
dbg_focus_release(struct ToriRSChrome* ui)
{
    int const had = ui->focus;

    if( had < 0 )
        return;
    (void)ToriRSChrome_FocusWidget(ui, -1, 0);
    if( dbg_valid_widget(ui, had) && ui->widgets[had].kind == TORIRS_CHROME_W_COLORPICK )
        ToriRSChrome_ColorPickCommitText(ui, had);
}

/* ---- the text fields' selection and clipboard half ------------------------
 *
 * The smallest selection that is honest: ALL of the focused field, or nothing
 * (ToriRSChrome::select_all). It is what the two things people do to a field
 * most need -- replace what is in it, and take what is in it somewhere else
 * -- and it needs no anchor, no drag, and no per-widget state: the flag lives
 * on the instance beside the focus it describes, and anything that moves the
 * caret or the focus drops it. A field was cleared one Backspace a character
 * before this (2026-11-09).
 *
 * The clipboard itself is the host's: this module reaches nothing outside the
 * C library, so the App reads and writes the OS clipboard and hands the text
 * across (ToriRSChrome_Text out, ToriRSChrome_InputInsertText in).
 */

int
ToriRSChrome_InputFocused(struct ToriRSChrome const* ui)
{
    int kind;

    assert(ui);
    if( !dbg_valid_widget(ui, ui->focus) )
        return -1;
    kind = ui->widgets[ui->focus].kind;
    if( kind != TORIRS_CHROME_W_TEXTINPUT && kind != TORIRS_CHROME_W_TEXTAREA &&
        kind != TORIRS_CHROME_W_COLORPICK )
        return -1;
    return ui->focus;
}

int
ToriRSChrome_InputAllSelected(struct ToriRSChrome const* ui)
{
    return ToriRSChrome_InputFocused(ui) >= 0 && ui->select_all;
}

int
ToriRSChrome_InputSelectAll(struct ToriRSChrome* ui)
{
    int const field = ToriRSChrome_InputFocused(ui);

    if( field < 0 )
        return 0;
    /* The caret to the end first -- that is a caret move, which drops the
     * flag -- and then the flag. */
    (void)ToriRSChrome_FocusWidget(ui, field, (int)strlen(ui->widgets[field].text));
    if( !ui->select_all )
    {
        ui->select_all = 1;
        dbg_dirty_widget_paint(ui, field);
    }
    return 1;
}

/** Drop the selection without touching the content: the field it was drawn
 *  in repaints. What a click or a caret key does to it. */
static void
dbg_select_drop(struct ToriRSChrome* ui)
{
    if( !ui->select_all )
        return;
    ui->select_all = 0;
    dbg_dirty_widget_paint(ui, ui->focus);
}

/**
 * The selected content goes: what typing over it, pasting over it, Backspace
 * and Delete all start with. @return 1 when there was a selection (the field
 * is then empty, its caret at 0, and the caller records the change).
 */
static int
dbg_select_erase(struct ToriRSChrome* ui, struct ToriRSChromeWidget* w)
{
    if( !ui->select_all )
        return 0;
    ui->select_all = 0;
    w->text[0] = '\0';
    w->caret = 0;
    if( w->kind == TORIRS_CHROME_W_TEXTAREA )
        w->scroll = 0;
    return 1;
}

/** Record that the focused field's content changed, as a keystroke does. */
static void
dbg_input_changed(struct ToriRSChrome* ui, struct ToriRSChromeWidget const* w)
{
    dbg_change_widget_layout(
        ui,
        ui->focus,
        TORIRS_CHROME_CHANGE_WIDGET_TEXT |
            (w->kind == TORIRS_CHROME_W_TEXTAREA ? TORIRS_CHROME_CHANGE_WIDGET_SELECTED : 0));
    dbg_dirty_widget(ui, ui->focus);
}

int
ToriRSChrome_InputInsertText(struct ToriRSChrome* ui, char const* text)
{
    char add[TORIRS_CHROME_INPUT_MAX];
    struct ToriRSChromeWidget* w;
    int field;
    int area;
    int len;
    int room;
    int count = 0;
    /* A control character waiting to be written as a space: one space for a
     * run of them (so "a\r\nb" is "a b", not "a  b"), and none at either end
     * of what is pasted -- a line copied out of a text editor brings its
     * newline along, and a name with a space on the end of it is a different
     * name. */
    int gap = 0;

    assert(ui);
    assert(text);
    field = ToriRSChrome_InputFocused(ui);
    if( field < 0 )
        return 0;
    w = &ui->widgets[field];
    area = w->kind == TORIRS_CHROME_W_TEXTAREA;
    /* A selection is replaced, so its bytes are room too -- but it is only
     * erased once something is known to go in its place: pasting a clipboard
     * of nothing this field can hold leaves the field as it was. */
    len = ui->select_all ? 0 : (int)strlen(w->text);
    room = TORIRS_CHROME_INPUT_MAX - 1 - len;

    for( unsigned char const* p = (unsigned char const*)text; *p && count < room; p++ )
    {
        unsigned char const c = *p;

        if( c == '\r' && p[1] == '\n' )
            continue;
        if( c < 0x20 || c == 0x7F )
        {
            /* A multiline field keeps its line breaks. */
            if( area && (c == '\n' || c == '\r') )
            {
                gap = 0;
                add[count++] = '\n';
                continue;
            }
            gap = count > 0;
            continue;
        }
        /* Past printable ASCII: the fonts have no glyph for it, and
         * ToriRSChrome_KeyChar refuses it the same way. */
        if( c > 0x7E )
            continue;
        if( gap )
        {
            /* The space and the character after it, or neither. */
            if( count + 2 > room )
                break;
            gap = 0;
            add[count++] = ' ';
        }
        add[count++] = (char)c;
    }
    if( count == 0 )
        return 0;

    (void)dbg_select_erase(ui, w);
    len = (int)strlen(w->text);
    if( w->caret < 0 )
        w->caret = 0;
    if( w->caret > len )
        w->caret = len;
    memmove(w->text + w->caret + count, w->text + w->caret, (size_t)(len - w->caret) + 1);
    memcpy(w->text + w->caret, add, (size_t)count);
    w->caret += count;
    if( area )
        dbg_textarea_scroll_to_caret(ui, w);
    dbg_input_changed(ui, w);
    return count;
}

/**
 * Rows the open list of `w` shows at once.
 *
 * A VALUE list: its options, at most TORIRS_CHROME_DROPDOWN_ROWS, the
 * authored ceiling every presentation of a select shares. A MENU
 * (ToriRSChrome_MenuDrop) shows its rows: every one of them where the surface
 * has the height, and no more than the surface holds less two rows -- the
 * margin that keeps the list clear of the bar it opened from wherever
 * dbg_dropdown_rect folds it -- and only a menu longer than that scrolls
 * (2026-11-09: the editor's View menu is some fifty rows, and at the value
 * list's ceiling it was ten of them behind a scrollbar). A chrome that never
 * stated its surface (ToriRSChrome_SetSurface) has no height to open into and
 * keeps the ceiling.
 *
 * THE one answer, asked by the clamp, the list's box, its bar, its hit test
 * and the wheel: two of them counting separately is a list that draws rows it
 * cannot scroll to.
 */
static int
dbg_dropdown_rows_of(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    int cap = TORIRS_CHROME_DROPDOWN_ROWS;

    if( w->menu_mode && ui->surface_h > 0 )
    {
        cap = (ui->surface_h - 2 * DBG_DROP_LIST_PAD) / DBG_DROP_ROW_H - 2;
        if( cap < 1 )
            cap = 1;
    }
    return w->option_count < cap ? w->option_count : cap;
}

/** Keep `selected` inside the list and the scroll window over the selection. */
static void
dbg_dropdown_clamp(struct ToriRSChrome const* ui, struct ToriRSChromeWidget* w)
{
    int rows;

    if( w->selected >= w->option_count )
        w->selected = w->option_count - 1;
    if( w->selected < -1 )
        w->selected = -1;

    rows = dbg_dropdown_rows_of(ui, w);
    if( w->scroll > w->option_count - rows )
        w->scroll = w->option_count - rows;
    if( w->scroll < 0 )
        w->scroll = 0;
}

int
ToriRSChrome_MenuDrop(
    struct ToriRSChrome* ui,
    int panel,
    char const* title,
    char const* const* options,
    int option_count)
{
    int const h = ToriRSChrome_Dropdown(ui, panel, "", options, option_count, -1);
    if( h < 0 )
        return -1;
    /* The title rides in `text`, like a MENUITEM's, because menu-mode draws it
     * as the whole closed state; `label` stays empty so the dropdown-rect
     * label offset is zero and the list opens flush under the title. */
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, title);
    ui->widgets[h].menu_mode = 1;
    ui->widgets[h].selected = -1;
    return h;
}

void
ToriRSChrome_SetHidden(struct ToriRSChrome* ui, int widget, int hidden)
{
    assert(ui);
    if( !dbg_valid_widget(ui, widget) )
        return;
    if( ui->widgets[widget].hidden == (hidden ? 1 : 0) )
        return;
    ui->widgets[widget].hidden = hidden ? 1 : 0;
    dbg_change_widget_layout(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_HIDDEN);
    dbg_dirty_widget(ui, widget);
    /* Hiding the open dropdown takes its popup with it. */
    if( hidden && ui->dropdown_open == widget )
        dbg_dropdown_close(ui);
    if( hidden && ui->colorpick_open == widget )
        ToriRSChrome_ColorPickSetOpen(ui, widget, 0);
}

int
ToriRSChrome_Dropdown(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* const* options,
    int option_count,
    int selected)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_DROPDOWN);
    int count;
    if( h < 0 )
        return -1;
    count = dbg_legacy_option_count(ui, h, options, option_count);
    dbg_legacy_options_commit(ui, h, count);
    dbg_copy_widget(ui, h, ui->widgets[h].label, TORIRS_CHROME_LABEL_MAX, label);
    ui->widgets[h].options = options;
    ui->widgets[h].option_count = count;
    ui->widgets[h].options_hash =
        dbg_options_hash(options, ui->widgets[h].option_count);
    ui->widgets[h].selected = selected;
    dbg_dropdown_clamp(ui, &ui->widgets[h]);
    /* Open on the selection so a palette of hundreds does not open at the top
     * with the current choice off screen. */
    ui->widgets[h].scroll = ui->widgets[h].selected > 0 ? ui->widgets[h].selected : 0;
    dbg_dropdown_clamp(ui, &ui->widgets[h]);
    return h;
}

void
ToriRSChrome_DropdownSetOptions(
    struct ToriRSChrome* ui,
    int widget,
    char const* const* options,
    int option_count,
    int selected)
{
    struct ToriRSChromeWidget* w;
    uint64_t options_hash;
    uint32_t flags = 0;
    int count;
    int old_selected;

    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    count = dbg_legacy_option_count(ui, widget, options, option_count);
    options_hash = dbg_options_hash(options, count);
    if( selected >= count )
        selected = count - 1;
    if( selected < -1 )
        selected = -1;
    old_selected = w->selected;
    if( w->structured_options || w->option_count != count ||
        w->options_hash != options_hash )
        flags |= TORIRS_CHROME_CHANGE_WIDGET_OPTIONS;
    if( old_selected != selected )
        flags |= TORIRS_CHROME_CHANGE_WIDGET_SELECTED;

    /* Even equal contents replace the borrow: a caller handing ownership from
     * one stable palette to another may retire the old storage immediately. */
    if( w->structured_options )
        (void)dbg_structured_options_replace(ui, widget, NULL, 0);
    dbg_legacy_options_commit(ui, widget, count);
    w->structured_options = 0;
    w->structured_option_first = -1;
    w->selected_value[0] = '\0';
    w->options = options;
    if( flags == 0 )
        return;
    w->option_count = count;
    w->options_hash = options_hash;
    w->selected = selected;
    w->scroll = selected > 0 ? selected : 0;
    dbg_dropdown_clamp(ui, w);
    /* The rows under an open list just changed identity; leaving it open would
     * let the next click select something the user never saw. */
    if( ui->dropdown_open == widget )
        ui->dropdown_open = -1;
    dbg_dirty_widget(ui, widget);
    /* The caller is also the invalidation signal for a borrowed list. Its
     * address and length may legitimately stay fixed while its strings change. */
    dbg_change_widget_layout(
        ui,
        widget,
        flags);
}

static int
dbg_structured_selected(
    struct ToriRSChromeSelectOptionInput const* options,
    int option_count,
    char const* selected_value)
{
    char const* wanted = selected_value ? selected_value : "";

    for( int i = 0; i < option_count; i++ )
        if( options[i].value && strcmp(options[i].value, wanted) == 0 )
            return i;
    return -1;
}

int
ToriRSChrome_DropdownStructured(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    struct ToriRSChromeSelectOptionInput const* options,
    int option_count,
    char const* selected_value)
{
    int const handle = dbg_widget_add(ui, panel, TORIRS_CHROME_W_DROPDOWN);
    struct ToriRSChromeWidget* widget;

    if( handle < 0 )
        return -1;
    if( !dbg_structured_options_replace(ui, handle, options, option_count) )
    {
        ToriRSChrome_WidgetRemove(ui, handle);
        return -1;
    }
    widget = &ui->widgets[handle];
    dbg_copy(widget->label, TORIRS_CHROME_LABEL_MAX, label);
    widget->structured_options = 1;
    widget->options = NULL;
    widget->option_count = option_count;
    widget->options_hash = dbg_structured_options_hash(options, option_count);
    widget->selected = dbg_structured_selected(options, option_count, selected_value);
    dbg_copy(
        widget->selected_value,
        TORIRS_CHROME_SELECT_VALUE_MAX,
        selected_value);
    widget->scroll = widget->selected > 0 ? widget->selected : 0;
    dbg_dropdown_clamp(ui, widget);
    return handle;
}

void
ToriRSChrome_DropdownSetStructuredOptions(
    struct ToriRSChrome* ui,
    int widget,
    struct ToriRSChromeSelectOptionInput const* options,
    int option_count,
    char const* selected_value)
{
    struct ToriRSChromeWidget* dropdown;
    uint64_t hash;
    uint32_t flags = 0;
    int selected;

    if( !dbg_valid_widget(ui, widget) ||
        ui->widgets[widget].kind != TORIRS_CHROME_W_DROPDOWN || option_count < 0 ||
        option_count > TORIRS_CHROME_SELECT_OPTIONS_MAX ||
        (option_count > 0 && !options) )
        return;
    dropdown = &ui->widgets[widget];
    hash = dbg_structured_options_hash(options, option_count);
    selected = dbg_structured_selected(options, option_count, selected_value);
    if( !dropdown->structured_options || dropdown->option_count != option_count ||
        dropdown->options_hash != hash )
        flags |= TORIRS_CHROME_CHANGE_WIDGET_OPTIONS;
    if( dropdown->selected != selected ||
        strcmp(dropdown->selected_value, selected_value ? selected_value : "") != 0 )
        flags |= TORIRS_CHROME_CHANGE_WIDGET_SELECTED;
    if( flags == 0 )
        return;
    if( !dbg_structured_options_replace(ui, widget, options, option_count) )
        return;
    dbg_legacy_options_release(ui, widget);
    dropdown->structured_options = 1;
    dropdown->options = NULL;
    dropdown->option_count = option_count;
    dropdown->options_hash = hash;
    dropdown->selected = selected;
    dbg_copy(
        dropdown->selected_value,
        TORIRS_CHROME_SELECT_VALUE_MAX,
        selected_value);
    dropdown->scroll = selected > 0 ? selected : 0;
    dbg_dropdown_clamp(ui, dropdown);
    if( ui->dropdown_open == widget )
        ui->dropdown_open = -1;
    dbg_dirty_widget(ui, widget);
    dbg_change_widget_layout(ui, widget, flags);
}

int
ToriRSChrome_DropdownSelected(struct ToriRSChrome const* ui, int widget)
{
    if( !dbg_valid_widget(ui, widget) )
        return -1;
    return ui->widgets[widget].selected;
}

char const*
ToriRSChrome_DropdownSelectedValue(
    struct ToriRSChrome const* ui,
    int widget)
{
    struct ToriRSChromeWidget const* dropdown;
    struct ToriRSChromeSelectOption const* option;

    if( !dbg_valid_widget(ui, widget) ||
        ui->widgets[widget].kind != TORIRS_CHROME_W_DROPDOWN )
        return "";
    dropdown = &ui->widgets[widget];
    option = dbg_structured_option(ui, dropdown, dropdown->selected);
    if( option )
        return option->value;
    if( dropdown->structured_options )
        return dropdown->selected_value;
    return dbg_option_label(ui, dropdown, dropdown->selected);
}

int
ToriRSChrome_DropdownOptionEnabled(
    struct ToriRSChrome const* ui,
    int widget,
    int option)
{
    if( !dbg_valid_widget(ui, widget) ||
        ui->widgets[widget].kind != TORIRS_CHROME_W_DROPDOWN )
        return 0;
    return dbg_option_enabled(ui, &ui->widgets[widget], option);
}

char const*
ToriRSChrome_DropdownOptionValue(
    struct ToriRSChrome const* ui,
    int widget,
    int option)
{
    struct ToriRSChromeWidget const* dropdown;
    struct ToriRSChromeSelectOption const* structured;

    if( !dbg_valid_widget(ui, widget) ||
        ui->widgets[widget].kind != TORIRS_CHROME_W_DROPDOWN )
        return "";
    dropdown = &ui->widgets[widget];
    structured = dbg_structured_option(ui, dropdown, option);
    return structured ? structured->value : dbg_option_label(ui, dropdown, option);
}

void
ToriRSChrome_DropdownSetSelected(struct ToriRSChrome* ui, int widget, int selected)
{
    struct ToriRSChromeWidget* w;
    char const* value = "";

    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    if( selected >= w->option_count )
        selected = w->option_count - 1;
    if( selected < -1 )
        selected = -1;
    if( w->structured_options )
    {
        struct ToriRSChromeSelectOption const* option =
            dbg_structured_option(ui, w, selected);
        value = option ? option->value : "";
    }
    if( w->selected == selected &&
        (!w->structured_options || strcmp(w->selected_value, value) == 0) )
        return;
    w->selected = selected;
    if( w->structured_options )
        dbg_copy(w->selected_value, TORIRS_CHROME_SELECT_VALUE_MAX, value);
    dbg_dropdown_clamp(ui, w);
    dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
    dbg_dirty_widget_paint(ui, widget);
}

int
ToriRSChrome_Separator(struct ToriRSChrome* ui, int panel)
{
    return dbg_widget_add(ui, panel, TORIRS_CHROME_W_SEPARATOR);
}

int
ToriRSChrome_MenuItem(struct ToriRSChrome* ui, int panel, char const* text)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_MENUITEM);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, text);
    return h;
}

int
ToriRSChrome_Button(struct ToriRSChrome* ui, int panel, char const* text)
{
    int const h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_BUTTON);
    if( h < 0 )
        return -1;
    dbg_copy_widget(ui, h, ui->widgets[h].text, TORIRS_CHROME_INPUT_MAX, text);
    return h;
}

/* ---- tabs ---------------------------------------------------------------- */

int
ToriRSChrome_Tabs(
    struct ToriRSChrome* ui,
    int panel,
    char const* const* titles,
    int title_count,
    int selected)
{
    int h;
    int count;

    assert(ui);
    assert(titles || title_count == 0);
    h = dbg_widget_add(ui, panel, TORIRS_CHROME_W_TABSTRIP);
    if( h < 0 )
        return -1;
    count = dbg_legacy_option_count(ui, h, titles, title_count);
    dbg_legacy_options_commit(ui, h, count);
    ui->widgets[h].options = titles;
    ui->widgets[h].option_count = count;
    ui->widgets[h].options_hash = dbg_options_hash(titles, count);
    /* The strip belongs to no tab: one that stamped itself with tab 0 would
     * vanish the moment tab 1 was chosen, taking the only way back with it. */
    ui->widgets[h].tab = -1;
    if( selected < 0 || selected >= count )
        selected = 0;
    ui->widgets[h].selected = selected;
    ui->panels[panel].active_tab = selected;
    /* Adding a strip to a panel that is already mounted changes that panel's
     * active tab. The widget ADD carries the strip's own selection, but it
     * cannot stand in for the distinct panel-level visibility decision. */
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_TAB);
    return h;
}

void
ToriRSChrome_TabsSetTitles(
    struct ToriRSChrome* ui,
    int widget,
    char const* const* titles,
    int title_count)
{
    struct ToriRSChromeWidget* w;
    uint64_t options_hash;
    uint32_t flags = 0;
    int count;
    int old_selected;

    assert(ui);
    assert(titles || title_count == 0);
    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    count = dbg_legacy_option_count(ui, widget, titles, title_count);
    options_hash = dbg_options_hash(titles, count);
    old_selected = w->selected;
    if( w->option_count != count || w->options_hash != options_hash )
        flags |= TORIRS_CHROME_CHANGE_WIDGET_OPTIONS;
    w->options = titles;
    if( flags == 0 )
        return;
    dbg_legacy_options_commit(ui, widget, count);
    w->option_count = count;
    w->options_hash = options_hash;
    if( w->selected >= count )
        w->selected = count > 0 ? count - 1 : 0;
    if( old_selected != w->selected )
        flags |= TORIRS_CHROME_CHANGE_WIDGET_SELECTED;
    ui->panels[w->panel].active_tab = w->selected;
    dbg_change_panel(
        ui,
        w->panel,
        TORIRS_CHROME_CHANGE_PANEL_TAB | TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_widget(ui, widget);
    dbg_change_widget_layout(
        ui,
        widget,
        flags);
}

int
ToriRSChrome_PanelActiveTab(struct ToriRSChrome const* ui, int panel)
{
    if( !dbg_valid_panel(ui, panel) )
        return 0;
    return ui->panels[panel].active_tab;
}

void
ToriRSChrome_PanelSetActiveTab(struct ToriRSChrome* ui, int panel, int tab)
{
    assert(ui);
    if( !dbg_valid_panel(ui, panel) )
        return;
    if( tab < 0 )
        tab = 0;
    if( ui->panels[panel].active_tab == tab )
        return;
    ui->panels[panel].active_tab = tab;
    dbg_change_panel(
        ui,
        panel,
        TORIRS_CHROME_CHANGE_PANEL_TAB | TORIRS_CHROME_CHANGE_PANEL_RECT);
    /* The rows about to appear are a different set from the ones going away, so
     * a scroll offset measured against the old tab means nothing on the new
     * one -- and a tab that opened already scrolled reads as a broken panel. */
    ui->panels[panel].scroll_y = 0;
    /* Whatever was focused or hovered may be on the tab that just left. */
    if( ui->focus >= 0 && ui->widgets[ui->focus].panel == panel )
        dbg_focus_release(ui);
    if( ui->hover >= 0 && ui->widgets[ui->hover].panel == panel )
        ui->hover = -1;
    if( ui->dropdown_open >= 0 && ui->widgets[ui->dropdown_open].panel == panel )
        dbg_dropdown_close(ui);
    if( ui->colorpick_open >= 0 && ui->widgets[ui->colorpick_open].panel == panel )
        ToriRSChrome_ColorPickSetOpen(ui, ui->colorpick_open, 0);
    for( int w = ui->panels[panel].first_widget; w >= 0; w = ui->widgets[w].next )
        if( ui->widgets[w].kind == TORIRS_CHROME_W_TABSTRIP )
        {
            ui->widgets[w].selected = tab;
            dbg_change_widget(ui, w, TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
            break;
        }
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_PanelBeginTab(struct ToriRSChrome* ui, int panel, int tab)
{
    assert(ui);
    if( !dbg_valid_panel(ui, panel) )
        return;
    ui->panels[panel].build_tab = tab < 0 ? -1 : tab;
}

void
ToriRSChrome_PanelSetTitle(struct ToriRSChrome* ui, int panel, char const* title)
{
    assert(ui);
    assert(title);
    if( !dbg_valid_panel(ui, panel) )
        return;
    if( strcmp(ui->panels[panel].title, title) == 0 )
        return;
    dbg_copy(ui->panels[panel].title, TORIRS_CHROME_LABEL_MAX, title);
    dbg_change_panel(
        ui,
        panel,
        TORIRS_CHROME_CHANGE_PANEL_TITLE | TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_PanelSetScrollable(struct ToriRSChrome* ui, int panel, int scrollable)
{
    assert(ui);
    if( !dbg_valid_panel(ui, panel) )
        return;
    if( ui->panels[panel].scrollable == (scrollable ? 1 : 0) )
        return;
    ui->panels[panel].scrollable = scrollable ? 1 : 0;
    if( !ui->panels[panel].scrollable )
        ui->panels[panel].scroll_y = 0;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

/* ---- mutation ------------------------------------------------------------ */

void
ToriRSChrome_SetText(struct ToriRSChrome* ui, int widget, char const* text)
{
    struct ToriRSChromeWidget* w;
    char buf[TORIRS_CHROME_INPUT_MAX];

    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    dbg_note_truncation(ui, widget, TORIRS_CHROME_TRUNC_TEXT, text, TORIRS_CHROME_INPUT_MAX);
    dbg_copy(buf, TORIRS_CHROME_INPUT_MAX, text);
    /* Compare-then-set is the whole point of retained mode: an app that
     * rewrites its frame counter every frame with the same string does no
     * work at all. */
    if( strcmp(w->text, buf) == 0 )
        return;
    /* A wrapped label or a stacked key/value can change its line count with
     * its text, and a row whose height moved needs the layout, not a paint:
     * painted only, the new lines draw over the row below. */
    int const height_was = dbg_widget_height(ui, w);
    memcpy(w->text, buf, sizeof(buf));
    if( w->caret > (int)strlen(w->text) )
        w->caret = (int)strlen(w->text);
    /* A shorter value has fewer lines, and an offset measured against the old
     * one leaves a multiline box scrolled past everything it now holds --
     * which draws as an empty field that the user cannot scroll back up. */
    if( w->kind == TORIRS_CHROME_W_TEXTAREA )
        dbg_textarea_scroll_to_caret(ui, w);
    dbg_change_widget(
        ui,
        widget,
        TORIRS_CHROME_CHANGE_WIDGET_TEXT |
            (w->kind == TORIRS_CHROME_W_TEXTAREA
                 ? TORIRS_CHROME_CHANGE_WIDGET_SELECTED
                 : 0));
    if( ((ui->panels[w->panel].style == TORIRS_CHROME_PANEL_WINDOW &&
          ui->panels[w->panel].fixed_w > 0 && dbg_widget_height(ui, w) == height_was) ||
         w->kind == TORIRS_CHROME_W_TEXTAREA ||
         w->kind == TORIRS_CHROME_W_COLORPICK) )
        dbg_dirty_widget_paint(ui, widget);
    else
    {
        dbg_change_panel(ui, w->panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
        dbg_dirty_widget(ui, widget);
    }
}

void
ToriRSChrome_SetLabel(struct ToriRSChrome* ui, int widget, char const* label)
{
    struct ToriRSChromeWidget* w;
    char buf[TORIRS_CHROME_LABEL_MAX];

    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    dbg_note_truncation(ui, widget, TORIRS_CHROME_TRUNC_LABEL, label, TORIRS_CHROME_LABEL_MAX);
    dbg_copy(buf, TORIRS_CHROME_LABEL_MAX, label);
    if( strcmp(w->label, buf) == 0 )
        return;
    {
        int const height_was = dbg_widget_height(ui, w);
        int same_shape = (w->label[0] == '\0') == (buf[0] == '\0');
        memcpy(w->label, buf, sizeof(buf));
        /* A key/value's key is half of whether the row stacks. */
        same_shape = same_shape && dbg_widget_height(ui, w) == height_was;
        dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_LABEL);
        if( same_shape && ui->panels[w->panel].style == TORIRS_CHROME_PANEL_WINDOW &&
            ui->panels[w->panel].fixed_w > 0 )
            dbg_dirty_widget_paint(ui, widget);
        else
        {
            dbg_change_panel(ui, w->panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
            dbg_dirty_widget(ui, widget);
        }
    }
}

int
ToriRSChrome_PanelScroll(struct ToriRSChrome const* ui, int panel)
{
    assert(ui);
    if( panel < 0 || panel >= ui->panel_count )
        return 0;
    return ui->panels[panel].scroll_y;
}

void
ToriRSChrome_PanelSetScroll(struct ToriRSChrome* ui, int panel, int scroll)
{
    assert(ui);
    if( panel < 0 || panel >= ui->panel_count )
        return;
    if( scroll < 0 )
        scroll = 0;
    if( ui->panels[panel].scroll_y == scroll )
        return;
    ui->panels[panel].scroll_y = scroll;
    dbg_dirty_panel(ui, panel);
}

void
ToriRSChrome_SetColor(struct ToriRSChrome* ui, int widget, uint32_t color)
{
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].color == color )
        return;
    ui->widgets[widget].color = color;
    dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_COLOR);
    dbg_dirty_widget_paint(ui, widget);
}

void
ToriRSChrome_SetProgress(struct ToriRSChrome* ui, int widget, int percent)
{
    struct ToriRSChromeWidget* w;

    if( !dbg_valid_widget(ui, widget) )
        return;
    w = &ui->widgets[widget];
    if( w->kind != TORIRS_CHROME_W_LABEL ||
        w->label_style != TORIRS_CHROME_LABEL_PROGRESS )
        return;
    if( percent < 0 )
        percent = 0;
    if( percent > 100 )
        percent = 100;
    if( w->selected == percent )
        return;
    w->selected = percent;
    dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
    dbg_dirty_widget_paint(ui, widget);
}

void
ToriRSChrome_SetChecked(struct ToriRSChrome* ui, int widget, int checked)
{
    checked = checked ? 1 : 0;
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].checked == checked )
        return;
    ui->widgets[widget].checked = checked;
    dbg_change_widget(ui, widget, TORIRS_CHROME_CHANGE_WIDGET_CHECKED);
    if( ui->widgets[widget].kind == TORIRS_CHROME_W_COLORPICK )
        dbg_dirty_widget(ui, widget);
    else
        dbg_dirty_widget_paint(ui, widget);
}

void
ToriRSChrome_SetDisabled(struct ToriRSChrome* ui, int widget, int disabled)
{
    disabled = disabled ? 1 : 0;
    assert(ui);
    if( !dbg_valid_widget(ui, widget) || ui->widgets[widget].disabled == disabled )
        return;
    ui->widgets[widget].disabled = disabled;
    /* A button that has just become unavailable must not keep the press it was
     * holding, or releasing the mouse would fire the command anyway. */
    if( disabled && ui->press == widget )
        ui->press = -1;
    /* A repaint and no dbg_change_widget: the command stream has no field for
     * this yet, so queueing a mutation would spend a journal slot stating a
     * flag that means something else. Foreign executors therefore draw the
     * control as live until the protocol carries it; the ACTION is refused by
     * the plugin host for every presenter (@see PluginHost_PanelDispatch), so
     * a press on one there is ignored rather than honoured. */
    dbg_dirty_widget_paint(ui, widget);
}

int
ToriRSChrome_Disabled(struct ToriRSChrome const* ui, int widget)
{
    assert(ui);
    return dbg_valid_widget(ui, widget) ? ui->widgets[widget].disabled : 0;
}

int
ToriRSChrome_Checked(struct ToriRSChrome const* ui, int widget)
{
    return dbg_valid_widget(ui, widget) ? ui->widgets[widget].checked : 0;
}

char const*
ToriRSChrome_Text(struct ToriRSChrome const* ui, int widget)
{
    return dbg_valid_widget(ui, widget) ? ui->widgets[widget].text : "";
}

void
ToriRSChrome_SetCaretVisible(struct ToriRSChrome* ui, int visible)
{
    visible = visible ? 1 : 0;
    assert(ui);
    if( ui->caret_visible == visible )
        return;
    ui->caret_visible = visible;
    /* Only the panel holding the focused input repaints for a blink. */
    if( ui->focus >= 0 )
        dbg_dirty_widget_paint(ui, ui->focus);
}

/* ---- layout -------------------------------------------------------------- */

/** Natural content width of one row, before the panel's padding. */
static int
dbg_widget_width(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    {
        int const ext = dbg_ext_width(ui, w);
        if( ext >= 0 )
            return ext;
    }
    switch( w->kind )
    {
    /* No `w->text ? .. : 0` anywhere below: `text` and `label` are fixed-size
     * ARRAYS on the widget, never pointers, so the test is always true and the
     * compiler says so. An empty one measures 0, which is what it wanted. */
    case TORIRS_CHROME_W_LABEL:
        if( w->label_style == TORIRS_CHROME_LABEL_KEY_VALUE )
            return ToriRSChrome_MeasureTextQ(
                       ui->theme.font_row, ui->scale_q, w->label) +
                   DBG_ROW_NAME_GAP +
                   ToriRSChrome_MeasureTextQ(
                       ui->theme.font_row, ui->scale_q, w->text) +
                   2 * DBG_INPUT_PAD_X;
        {
            int const label_w = ToriRSChrome_MeasureTextQ(
                ui->theme.font_row, ui->scale_q, w->label);
            int const text_w = ToriRSChrome_MeasureTextQ(
                ui->theme.font_row, ui->scale_q, w->text);
            return (label_w > text_w ? label_w : text_w) +
                   (w->label_style == TORIRS_CHROME_LABEL_PLAIN
                        ? 0
                        : 2 * DBG_INPUT_PAD_X);
        }
    case TORIRS_CHROME_W_CHECKBOX:
        return DBG_CHECK_W + DBG_CHECK_GAP +
               ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label);
    case TORIRS_CHROME_W_LISTROW:
        if( w->row_locked && !w->row_action )
        {
            int const label_w = ToriRSChrome_MeasureTextQ(
                ui->theme.font_row, ui->scale_q, w->label);
            int const summary_w = ToriRSChrome_MeasureTextQ(
                ui->theme.font_row, ui->scale_q, w->text);
            return (label_w > summary_w ? label_w : summary_w) +
                   DBG_ROW_NAME_GAP;
        }
        /* Name, then the fixed furniture at the right end. A row that cannot
         * have its natural width is TRUNCATED at draw rather than laid out
         * narrower -- the switch has to stay reachable at the same x down the
         * whole list, which is what makes it a list instead of a form. */
        return ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label) +
               DBG_ROW_NAME_GAP + (w->row_action ? DBG_ROW_ICON + DBG_ROW_ICON_GAP : 0) +
               (w->row_locked ? 0 : DBG_TOGGLE_W);
    case TORIRS_CHROME_W_TEXTINPUT:
    {
        int box_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->text) +
                    2 * DBG_INPUT_PAD_X + 2 * DBG_RULE;
        if( box_w < DBG_INPUT_MIN_W )
            box_w = DBG_INPUT_MIN_W;
        return dbg_row_stacked_width(ui, w, box_w);
    }
    case TORIRS_CHROME_W_TEXTAREA:
        /*
         * A minimum, not a fit. The value is WRAPPED, so there is no width at
         * which it stops needing one -- measuring the string would ask for a
         * panel as wide as the longest list anyone ever pastes in. What the
         * box does want is enough room to be worth wrapping into, which is the
         * one-line field's minimum plus the caption column it does not use.
         */
        return DBG_LABEL_W + DBG_INPUT_MIN_W;
    case TORIRS_CHROME_W_CUSTOM:
        /* It fills the content column, but still asks an auto-sized panel for
         * the same useful minimum as a multiline editor. */
        return DBG_LABEL_W + DBG_INPUT_MIN_W;
    case TORIRS_CHROME_W_COLORPICK:
    {
        /* The hex is a fixed seven characters, so the box is measured from the
         * string it will ALWAYS hold rather than from the one it holds now --
         * otherwise the column twitches by a pixel or two as the value changes
         * under the cursor. */
        int box_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, "#FFFFFF") +
                    DBG_SWATCH + DBG_SWATCH_GAP + 2 * DBG_INPUT_PAD_X + 2 * DBG_RULE;
        if( box_w < DBG_INPUT_MIN_W )
            box_w = DBG_INPUT_MIN_W;
        return dbg_row_stacked_width(ui, w, box_w);
    }
    case TORIRS_CHROME_W_MENUITEM:
        /* In a WINDOW panel this is a button and is measured as one; the
         * menu-style panel measures its own rows in dbg_build_menu. */
        return DBG_LABEL_W;
    case TORIRS_CHROME_W_DROPDOWN:
    {
        int box_w = DBG_INPUT_MIN_W;
        /* Sized to the widest option, so choosing one never resizes the panel
         * under the cursor. Palettes are built once, so this walk is not per
         * frame -- dbg_widget_width only runs on a dirty build. */
        for( int i = 0; i < w->option_count; i++ )
        {
            int const ow = dbg_measure_tabbed(
                ui->theme.font_row, ui->scale_q, dbg_option_label(ui, w, i), DBG_PX(16));
            if( ow > box_w )
                box_w = ow;
        }
        box_w += 2 * DBG_INPUT_PAD_X + 2 * DBG_RULE + DBG_DROP_ARROW_W;
        return dbg_row_stacked_width(ui, w, box_w);
    }
    case TORIRS_CHROME_W_MODELVIEW:
        return w->view_w + 2 * DBG_RULE;
    case TORIRS_CHROME_W_BUTTON:
        /* The label column's width, not the caption's -- see the BUTTON case
         * in dbg_build_window for why a column of buttons is not ragged. */
        return DBG_LABEL_W;
    case TORIRS_CHROME_W_TABSTRIP:
    {
        /* The natural width is every tab at its own caption width. A strip
         * wider than the panel is not clipped away, it is COMPRESSED at draw
         * time -- see dbg_tab_rect -- so this is the width that avoids that,
         * not a width the strip is guaranteed. */
        int total = 0;
        for( int i = 0; i < w->option_count; i++ )
            total += ToriRSChrome_MeasureTextQ(
                         ui->theme.font_row, ui->scale_q, dbg_option_label(ui, w, i)) +
                     2 * DBG_TAB_PAD_X;
        return total;
    }
    case TORIRS_CHROME_W_SEPARATOR:
    default:
        return 0;
    }
}

/** The string a LABEL row draws: its value where it has one, else its name. */
static char const*
dbg_label_string(struct ToriRSChromeWidget const* w)
{
    assert(w);
    return w->text[0] ? w->text : w->label;
}

/**
 * The width a PLAIN / PARAGRAPH label wraps at, or 0 for "do not wrap".
 *
 * A label row is a SENTENCE -- "Scaling draws the whole canvas larger, the 3D
 * scene included" under the scaling picker -- and it was drawn with one
 * `dbg_push_text` and given exactly one row of height, so the sentence was cut
 * at the panel border and the rest of it did not exist. Not truncated with a
 * mark; simply gone, mid-word, with empty panel underneath it. An explanatory
 * line nobody can finish reading is not an explanatory line.
 *
 * The WIDTH is the panel's business and not the plugin's, which is why this
 * lives here: a plugin cannot know how wide the pane it mounts into is, what
 * the executor did to it, or whether a scrollbar took ten pixels this frame.
 * It states a sentence; the presentation decides how many lines that is.
 *
 * Only a panel with a FIXED width wraps. An auto-sized panel takes its width
 * from `dbg_widget_width`, which asks for the whole string on one line -- so
 * there is nothing to wrap to, and wrapping against a width this measurement
 * is itself an input to would be circular.
 *
 * The scrollbar column is reserved whenever the panel CAN scroll, not when it
 * currently does. Whether it does is a function of the content height, which
 * is a function of this number: measure without the bar, and a panel that
 * turns out to overflow draws its rows ten pixels narrower than they were
 * measured, so the last line of a label reappears with nowhere to go. Ten
 * pixels of early wrapping on a panel that does not overflow is invisible;
 * a line that disagrees with its own row height is not.
 */
static int
dbg_label_wrap_w(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    int width;

    assert(ui);
    assert(w);
    if( w->kind != TORIRS_CHROME_W_LABEL )
        return 0;
    if( w->label_style != TORIRS_CHROME_LABEL_PLAIN &&
        w->label_style != TORIRS_CHROME_LABEL_PARAGRAPH )
        return 0;
    if( w->panel < 0 || w->panel >= TORIRS_CHROME_MAX_PANELS )
        return 0;
    width = dbg_panel_content_w(ui, w->panel);
    if( width <= 0 )
        return 0;
    /* The same pad the draw indents a PARAGRAPH by, taken off both sides. */
    if( w->label_style != TORIRS_CHROME_LABEL_PLAIN )
        width -= 2 * DBG_INPUT_PAD_X;
    return width > 0 ? width : 0;
}

/** Display lines one label row takes. One where it does not wrap. */
static int
dbg_label_lines(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    int const wrap_w = dbg_label_wrap_w(ui, w);
    char const* text;

    assert(ui);
    assert(w);
    text = dbg_label_string(w);
    if( wrap_w <= 0 || !text[0] )
        return 1;
    return ToriRSChrome_WrapTextQ(
        ui->theme.font_row, ui->scale_q, text, wrap_w, NULL, NULL, DBG_LABEL_LINES_MAX);
}

/**
 * The width a KEY_VALUE row's value wraps at, or 0 while the key and the
 * value share one line.
 *
 * The value is drawn right-aligned and the key left-aligned in the same box,
 * so a value wider than what the key leaves was drawn straight over the key
 * -- "Telemetry cost" under "12.3 us/f, 41 hooks, 3 ev/min, 1.2 KB/min" on a
 * phone (2026-12-03). The rule: a row that cannot hold both on one line puts
 * the key on a line of its own and wraps the value, still right-aligned, onto
 * the lines below it. Nothing is cut and nothing overlaps.
 *
 * Only a panel with a stated width can run out of room; an auto-sized one is
 * as wide as dbg_widget_width asks, which is key, gap and value on one line.
 * Asked by the height and the draw alike, so the two cannot disagree.
 */
static int
dbg_key_value_wrap_w(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    int inner;

    assert(ui);
    assert(w);
    if( w->kind != TORIRS_CHROME_W_LABEL || w->label_style != TORIRS_CHROME_LABEL_KEY_VALUE )
        return 0;
    if( w->panel < 0 || w->panel >= TORIRS_CHROME_MAX_PANELS || !w->text[0] )
        return 0;
    inner = dbg_panel_content_w(ui, w->panel) - 2 * DBG_INPUT_PAD_X;
    if( inner <= 0 )
        return 0;
    if( ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label) + DBG_ROW_NAME_GAP +
            ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->text) <=
        inner )
        return 0;
    return inner;
}

/** Lines a stacked KEY_VALUE row's value takes; 0 while it shares the key's. */
static int
dbg_key_value_lines(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    int const wrap_w = dbg_key_value_wrap_w(ui, w);

    if( wrap_w <= 0 )
        return 0;
    return ToriRSChrome_WrapTextQ(
        ui->theme.font_row, ui->scale_q, w->text, wrap_w, NULL, NULL, DBG_LABEL_LINES_MAX);
}

/** The pitch of a wrapped sentence. The grid's row in the older themes; in a
 *  round one, whose rows are tall enough for a finger, the text's own. */
static int
dbg_label_line_h(struct ToriRSChrome const* ui)
{
    return ui->theme.corner > 0
               ? ToriRSChrome_FontLineBoxQ(ui->theme.font_row, ui->scale_q) + DBG_PX(2)
               : DBG_ROW_H;
}

static int
dbg_label_pad(struct ToriRSChrome const* ui)
{
    return ui->theme.corner > 0 ? DBG_PX(8) : 0;
}

/**
 * Row height of one widget, excluding DBG_ROW_GAP.
 *
 * ONE height for every kind of row, not a height per widget.
 *
 * Each kind used to measure itself -- a checkbox as tall as its 17px art, an
 * input as tall as its line box plus its padding, a list row as tall as its
 * switch -- and the result was a column whose controls did not line up with
 * each other, and which did not line up with the same panel built by the CS2
 * executor either. A settings list that does not line up is failing at the one
 * thing a settings list does, so the grid wins and the contents are placed
 * inside it (centred, by dbg_row_text_baseline and the box arithmetic beside
 * it) rather than the other way round.
 *
 * DBG_ROW_H is comfortably over the p12 line box, so nothing is cropped. Still
 * takes the ToriRSChrome, because the two kinds that genuinely cannot live in
 * the grid -- a model view, which is sized by its caller, and a tab strip,
 * which is a strip and not a row -- are measured here too.
 *
 * A LABEL row is the one exception the grid grew, and it is still the grid: a
 * wrapped sentence is a whole number of these rows. @see dbg_label_wrap_w.
 */
static int
dbg_widget_height(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    {
        int const ext = dbg_ext_height(ui, w);
        if( ext >= 0 )
            return ext;
    }
    switch( w->kind )
    {
    case TORIRS_CHROME_W_LABEL:
        switch( w->label_style )
        {
        case TORIRS_CHROME_LABEL_HEADING:
            return DBG_PX(TORIRS_CHROME_M_HEADING_H);
        case TORIRS_CHROME_LABEL_KEY_VALUE:
            /* The key's line, and one more grid row per line of a value
             * that could not share it. @see dbg_key_value_wrap_w. */
            return DBG_PX(TORIRS_CHROME_M_DATA_ROW_H) + DBG_ROW_H * dbg_key_value_lines(ui, w);
        case TORIRS_CHROME_LABEL_ERROR:
            return DBG_PX(TORIRS_CHROME_M_DATA_ROW_H);
        case TORIRS_CHROME_LABEL_PROGRESS:
            return DBG_PX(TORIRS_CHROME_M_PROGRESS_H);
        case TORIRS_CHROME_LABEL_PARAGRAPH:
        case TORIRS_CHROME_LABEL_PLAIN:
        default:
            /* One row per wrapped line, so the row OWNS the space its own
             * sentence needs and the row under it starts below the last of
             * it. @see dbg_label_wrap_w. */
        {
            int const lines = dbg_label_lines(ui, w);

            return lines > 1 ? dbg_label_line_h(ui) * lines + dbg_label_pad(ui) : DBG_ROW_H * lines;
        }
        }
    case TORIRS_CHROME_W_MODELVIEW:
        return w->view_h + 2 * DBG_RULE;
    case TORIRS_CHROME_W_TABSTRIP:
        return DBG_TAB_H;
    case TORIRS_CHROME_W_TEXTAREA:
        /* The third kind that cannot live in the grid, and for the plainest
         * reason of the three: it is `rows` lines tall by construction, with
         * its caption on a row of its own above. */
        return (w->label[0] ? DBG_ROW_H : 0) + dbg_textarea_box_h(ui, w);
    case TORIRS_CHROME_W_CUSTOM:
        return (w->label[0] ? DBG_ROW_H : 0) + w->view_h + 2 * DBG_RULE;
    case TORIRS_CHROME_W_LISTROW:
        /* The locked-without-well shape is a semantic navigation button. Its
         * optional summary is a second retained text line rather than part of
         * the management roster's one-line name column. */
        if( w->row_locked && !w->row_action )
            return DBG_PX(TORIRS_CHROME_M_ACTION_ROW_H);
        return DBG_ROW_H;
    case TORIRS_CHROME_W_FREE:
        return 0;
    default:
        /* A caption that did not fit its column took a line of its own, so the
         * row is two lines tall. @see dbg_row_label_stacked. */
        return DBG_ROW_H + dbg_row_box_top(ui, w);
    }
}

/**
 * The baseline that centres one line of the row face in a box `h` tall.
 *
 * This is ToriDraw2D's own y_align == 1 arithmetic, which is what the CS2
 * executor's every TEXT component uses (`comp.text_v_align = 1`): the baseline
 * is `max_ascent + (h - max_ascent - max_descent) / 2` below the box top. The
 * baked faces have `line_box == max_ascent + max_descent` exactly -- p12 is
 * 12 + 4 == 16 -- so the line box stands in for the pair and the two
 * presentations land on the same pixel row.
 */
static int
dbg_row_text_baseline(struct ToriRSChrome const* ui, int box_y, int box_h)
{
    int const line_box = ToriRSChrome_FontLineBoxQ(ui->theme.font_row, ui->scale_q);
    return box_y + (box_h - line_box) / 2 +
           ToriRSChrome_FontLineHeightQ(ui->theme.font_row, ui->scale_q);
}

/* ---- display list -------------------------------------------------------- */

static struct ToriRSChromePrim*
dbg_prim_push(struct ToriRSChrome* ui)
{
    struct ToriRSChromePrim* p;
    if( ui->prim_count >= dbg_prim_capacity(ui) )
    {
        ui->overflow = 1;
        return NULL;
    }
    if( !ui->prims )
        ui->prims = dbg_storage_make(ui, (size_t)dbg_prim_capacity(ui), sizeof(*ui->prims));
    p = &ui->prims[ui->prim_count++];
    if( ui->prim_count > ui->prim_peak )
        ui->prim_peak = ui->prim_count;
    memset(p, 0, sizeof(*p));
    return p;
}

/**
 * A prim clipped to `clip` -- or NULL, and nothing pushed, when the clip is
 * EMPTY.
 *
 * Every prim here goes through this. An empty clip is the intersection of a
 * box with a window it lies wholly outside of (a keycap on a list row below
 * the panel's fold, a thumbnail scrolled off), and it means "nothing of this
 * shows". It must never reach the display list, because to every renderer
 * downstream a scissor of zero width or height is NO scissor (the GL and
 * soft3d paths test `scissor_w > 0 && scissor_h > 0` for "scissor set"): the
 * prim would be drawn whole, wherever it is. That is how the Catalog's shape
 * keycaps came to be painted in a column below their panel, the one part of
 * each dropped row that was not clipped (2026-11-09).
 */
static struct ToriRSChromePrim*
dbg_prim_push_in(struct ToriRSChrome* ui, struct ToriRSChromeRect clip)
{
    struct ToriRSChromePrim* p;
    if( clip.w <= 0 || clip.h <= 0 )
        return NULL;
    p = dbg_prim_push(ui);
    if( p )
        p->clip = clip;
    return p;
}

/**
 * One wrapped line, copied into the build's scratch and NUL-terminated.
 *
 * A TEXT prim BORROWS its string, and a wrapped line is a SLICE of a widget's
 * value rather than a string of its own -- the byte after it belongs to the
 * next line, so there is nowhere to put a terminator without destroying it.
 * @return NULL when the pool is exhausted, which raises `overflow` exactly as
 * running out of prims does.
 */
static char const*
dbg_wrap_line(struct ToriRSChrome* ui, char const* src, int len)
{
    char* out;

    assert(src);
    if( len < 0 )
        len = 0;
    if( ui->wrap_used + len + 1 > TORIRS_CHROME_WRAP_POOL )
    {
        ui->overflow = 1;
        return NULL;
    }
    if( !ui->wrap_pool )
        ui->wrap_pool = dbg_storage_make(ui, TORIRS_CHROME_WRAP_POOL, 1);
    out = ui->wrap_pool + ui->wrap_used;
    memcpy(out, src, (size_t)len);
    out[len] = '\0';
    ui->wrap_used += len + 1;
    return out;
}

/**
 * `text`, cut to `width` with an ellipsis where it had to cut.
 *
 * A value strip is as wide as the panel leaves it and a select's value is
 * whatever the plugin published, so the two do not negotiate: "Revision
 * default (Mouse wheel)" in a 200-pixel strip has to give somewhere. Clipping
 * alone -- which is all this had -- gives "Revision default (Mouse whe" with
 * the last glyph sliced down the middle and the arrow sitting on top of it,
 * which reads as a broken renderer rather than as a name too long for its box.
 *
 * It also made the ALIGNMENT look broken, which is the half that gave the
 * defect away: the caller centres a value that fits and left-aligns one that
 * does not, so a page of six rows had two centred and four hard against the
 * left edge. Elided here, every value fits, so every value is centred and the
 * column reads as a column.
 *
 * Three dots and not U+2026: the baked faces are the client's own, the glyph
 * is not in them, and a missing glyph measures as something and draws as
 * nothing -- an invisible cut is worse than a visible one.
 *
 * @return `text` itself when it fits, otherwise a wrap-pool copy that lives
 *         until the end of this build. NULL never: a pool that is full gives
 *         back the original, which clips exactly as it did before.
 */
static char const*
dbg_elide_text(struct ToriRSChrome* ui, int font_slot, char const* text, int width)
{
    static char const DBG_ELLIPSIS[] = "...";
    char buffer[TORIRS_CHROME_INPUT_MAX + sizeof(DBG_ELLIPSIS)];
    int const* adv;
    int budget;
    int px = 0;
    int kept = 0;
    char const* elided;

    assert(ui);
    assert(text);
    if( width <= 0 )
        return text;
    if( ToriRSChrome_MeasureTextQ(font_slot, ui->scale_q, text) <= width )
        return text;

    adv = dbg_advance_table(font_slot, ui->scale_q);
    budget = width - ToriRSChrome_MeasureTextQ(font_slot, ui->scale_q, DBG_ELLIPSIS);
    while( text[kept] && kept < (int)(sizeof(buffer) - sizeof(DBG_ELLIPSIS)) )
    {
        int const a = adv[(unsigned char)text[kept]];
        if( px + a > budget )
            break;
        px += a;
        kept++;
    }
    memcpy(buffer, text, (size_t)kept);
    memcpy(buffer + kept, DBG_ELLIPSIS, sizeof(DBG_ELLIPSIS));
    elided = dbg_wrap_line(ui, buffer, kept + (int)sizeof(DBG_ELLIPSIS) - 1);
    return elided ? elided : text;
}

/** @param trans 0 opaque .. 255 invisible, the client's sense. */
static void
dbg_push_rect_trans(
    struct ToriRSChrome* ui,
    int x,
    int y,
    int w,
    int h,
    uint32_t color,
    int filled,
    int trans,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromePrim* p;
    if( w <= 0 || h <= 0 )
        return;
    /* Fully transparent is not a primitive. The reference builds invisible
     * rects because they still carry a click op; ours carry nothing, so one
     * here would be a display-list slot spent painting nothing. */
    if( trans >= 255 )
        return;
    p = dbg_prim_push_in(ui, clip);
    if( !p )
        return;
    p->kind = TORIRS_CHROME_PRIM_RECT;
    p->x = x;
    p->y = y;
    p->w = w;
    p->h = h;
    p->color = color;
    p->filled = filled;
    p->trans = trans;
    p->clip = clip;
}

static void
dbg_push_rect(
    struct ToriRSChrome* ui,
    int x,
    int y,
    int w,
    int h,
    uint32_t color,
    int filled,
    struct ToriRSChromeRect clip)
{
    dbg_push_rect_trans(ui, x, y, w, h, color, filled, 0, clip);
}

/**
 * The band behind a text field's content when it is all selected
 * (ToriRSChrome::select_all), `w` wide from the content's first pixel.
 *
 * The theme's `text_selection` at `text_selection_trans`: in the two older
 * themes the focus outline's colour, thinned to 150 so the field's ink stays
 * readable over it -- the one colour that already means "this field has the
 * keyboard" is the right family for "and this is what the next key
 * replaces" -- and in the editor's a solid selection blue. An empty field
 * gets a sliver rather than nothing, so Ctrl+A in one still shows it took.
 */
static void
dbg_push_selection(
    struct ToriRSChrome* ui, int x, int y, int w, int h, struct ToriRSChromeRect clip)
{
    if( w < DBG_PX(3) )
        w = DBG_PX(3);
    dbg_push_rect_trans(
        ui, x, y, w, h, ui->theme.text_selection, 1, ui->theme.text_selection_trans, clip);
}

/** @param y the text baseline (ToriDraw2D_DrawString's y), not a box top. */
static void
dbg_push_text(
    struct ToriRSChrome* ui,
    int x,
    int y,
    char const* text,
    uint32_t color,
    int font_slot,
    int shadowed,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromePrim* p;
    assert(text);
    if( !text[0] )
        return;
    p = dbg_prim_push_in(ui, clip);
    if( !p )
        return;
    p->kind = TORIRS_CHROME_PRIM_TEXT;
    p->x = x;
    p->y = y;
    p->color = color;
    p->font_slot = font_slot;
    p->baseline = 1;
    /* OR, not assign: the theme flag can add the reference's drop shadow to
     * every string, but must never take one away from a call site that already
     * asked for it (the menu rows). */
    p->shadowed = shadowed || ui->theme.text_shadowed;
    p->text = text;
    p->clip = clip;
}

/** One baked image scaled into `w` x `h`; 0 x 0 means the image's own size. */
static void
dbg_push_sprite_box(
    struct ToriRSChrome* ui,
    int x,
    int y,
    int w,
    int h,
    int slot,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromePrim* p;

    /* 0 x 0 is the documented native-size request. A box with exactly one side
     * zero is a caller that computed a run and got it wrong, and silently
     * blitting the 16x5 grip middle at native size over a cap is not the
     * answer to that. */
    assert(w >= 0);
    assert(h >= 0);
    assert((w == 0) == (h == 0));
    p = dbg_prim_push_in(ui, clip);
    if( !p )
        return;
    p->kind = TORIRS_CHROME_PRIM_SPRITE;
    p->x = x;
    p->y = y;
    p->w = w;
    p->h = h;
    p->sprite_slot = slot;
    p->clip = clip;
}

/** One baked image at its native size. */
static void
dbg_push_sprite(
    struct ToriRSChrome* ui,
    int x,
    int y,
    int slot,
    struct ToriRSChromeRect clip)
{
    dbg_push_sprite_box(ui, x, y, 0, 0, slot, clip);
}

int
ToriRSChrome_SkinAvailable(struct ToriRSChrome const* ui, int slot)
{
    assert(ui);
    assert(slot >= 0);
    assert(slot < TORIRS_CHROME_SKIN_SLOT_COUNT);
    return (ui->skin_avail[slot >> 3] >> (slot & 7) & 1u) != 0;
}

static int
dbg_skin_has(struct ToriRSChrome const* ui, int slot)
{
    if( slot < 0 || slot >= TORIRS_CHROME_SKIN_SLOT_COUNT )
        return 0;
    return ToriRSChrome_SkinAvailable(ui, slot);
}

/**
 * Does the theme draw its furniture from the icon face?
 *
 * Asked at each site that has a glyph to offer, the way dbg_skin_has is asked
 * at each site that has art: a theme with no icon face falls through to what
 * the site drew before (@see ToriRSChromeTheme::font_icon).
 */
static int
dbg_theme_has_icons(struct ToriRSChrome const* ui)
{
    return ui->theme.font_icon == TORIRS_CHROME_FONT_ICON;
}

/**
 * One icon of the icon face, centred in `box`: `icon` is a
 * TORIRS_CHROME_ICON_* string (torirs_chrome_icons.h) or a widget's own
 * `glyph`, either of which outlives the prim that borrows it.
 *
 * Centred by its line box, which is the icon's em square, and by its
 * advance, which is the em: the same arithmetic at every scale, so an icon in
 * a box its own size lands on the box.
 */
static void
dbg_push_icon_glyph(
    struct ToriRSChrome* ui,
    struct ToriRSChromeRect box,
    char const* icon,
    uint32_t ink,
    struct ToriRSChromeRect clip)
{
    int const font = TORIRS_CHROME_FONT_ICON;
    int const w = ToriRSChrome_MeasureTextQ(font, ui->scale_q, icon);

    dbg_push_text(
        ui,
        box.x + (box.w - w) / 2,
        box.y + (box.h - ToriRSChrome_FontLineBoxQ(font, ui->scale_q)) / 2 +
            ToriRSChrome_FontLineHeightQ(font, ui->scale_q),
        icon,
        ink,
        font,
        0,
        clip);
}

/**
 * Fill a box by repeating a skin image across it, clipped to the box.
 *
 * The tile's own size is not known up here -- the drawer holds the pixels --
 * so this steps by a size the caller passes and lets the clip rect cut the
 * last row and column. Callers pass the size they uploaded; a wrong guess
 * costs overdraw at the edges, never a gap, because the step is what the
 * loop bounds use.
 */
static void
dbg_fill_tiled(
    struct ToriRSChrome* ui,
    int x,
    int y,
    int w,
    int h,
    int slot,
    int tile_w,
    int tile_h,
    struct ToriRSChromeRect clip)
{
    if( tile_w <= 0 || tile_h <= 0 )
        return;
    for( int ty = y; ty < y + h; ty += tile_h )
        for( int tx = x; tx < x + w; tx += tile_w )
            dbg_push_sprite(ui, tx, ty, slot, clip);
}

/** The overlap of two boxes; w or h comes back 0 when they do not meet. */
static struct ToriRSChromeRect
dbg_rect_clip(struct ToriRSChromeRect a, struct ToriRSChromeRect b)
{
    struct ToriRSChromeRect r;
    int const x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
    int const y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;

    r.x = a.x > b.x ? a.x : b.x;
    r.y = a.y > b.y ? a.y : b.y;
    r.w = x1 > r.x ? x1 - r.x : 0;
    r.h = y1 > r.y ? y1 - r.y : 0;
    return r;
}

/* ---- scrollbars ----------------------------------------------------------
 *
 * The client's bar, both of the ways the client draws it.
 *
 * With the baked skin present it is assembled from the six cache sprites
 * ~script31 assembles it from -- two arrow buttons, a track, and a grip whose
 * middle stretches between two 5px caps -- which is why the skin bake carries
 * exactly those six. Without them it falls back to the flat IF1 form the
 * client's own scrollbar_v renderer draws: a dark track, a grip, a highlight
 * down its top and left and a shadow down its bottom and right.
 *
 * Both forms are 16 chrome pixels wide, because that is the sprite's width and
 * the width ~script31 gives the column.
 */

/** Where the grip sits inside a bar, and how tall it is. */
struct DbgScrollGeom
{
    /** Screen y of the track (below the up arrow) and its length. */
    int track_y;
    int track_h;
    int grip_y;
    int grip_h;
};

/**
 * Resolve a bar's grip from the content it scrolls.
 *
 * ~script31's arithmetic: the grip is the visible fraction of the track, never
 * shorter than 10, and its travel is the leftover track spread across the
 * scroll range. Returns 0 when there is nothing to scroll, which is also the
 * answer to "should a bar be drawn at all".
 *
 * Everything is in pixels rather than rows so the same function serves the
 * draw, the hit test and the drag -- a grip whose position is computed twice
 * is a grip that jumps under the cursor.
 */
static int
dbg_scroll_geom(
    struct ToriRSChromeRect bar,
    int content_px,
    int view_px,
    int offset_px,
    int arrow_h,
    int grip_min,
    struct DbgScrollGeom* out)
{
    int range;

    assert(out);
    out->track_y = bar.y + arrow_h;
    out->track_h = bar.h - 2 * arrow_h;
    out->grip_y = out->track_y;
    out->grip_h = 0;
    if( out->track_h <= 0 || content_px <= 0 || view_px <= 0 || content_px <= view_px )
        return 0;

    out->grip_h = out->track_h * view_px / content_px;
    if( out->grip_h < grip_min )
        out->grip_h = grip_min;
    if( out->grip_h > out->track_h )
        out->grip_h = out->track_h;
    range = content_px - view_px;
    out->grip_y = out->track_y + (out->track_h - out->grip_h) * offset_px / range;
    return 1;
}

/** One arrow button: the baked sprite, or a wedge of rects when there is none. */
static void
dbg_push_scroll_arrow(
    struct ToriRSChrome* ui,
    int x,
    int y,
    int size,
    int slot,
    int down,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromeTheme const* th = &ui->theme;

    if( th->skin_dropdown && dbg_skin_has(ui, slot) )
    {
        dbg_push_sprite_box(ui, x, y, size, size, slot, clip);
        return;
    }
    /* A theme with an icon face: a bare chevron in the dim ink, no plate
     * under it -- the arrow of a field or a bar is a mark, not a button. */
    if( dbg_theme_has_icons(ui) )
    {
        struct ToriRSChromeRect box;
        box.x = x;
        box.y = y;
        box.w = size;
        box.h = size;
        dbg_push_icon_glyph(
            ui, box, down ? TORIRS_CHROME_ICON_CHEVRON_DOWN : TORIRS_CHROME_ICON_CHEVRON_UP,
            th->text_dim, clip);
        return;
    }
    /* The fallback wedge, drawn on a grip-coloured button so the arrow ends
     * still read as the two things you can press. Rects rather than a glyph:
     * the baked fonts carry no arrow, and the display list's only shape is a
     * rect anyway. */
    dbg_push_rect(ui, x, y, size, size, th->scroll_grip, 1, clip);
    dbg_push_rect(ui, x, y, size, size, th->scroll_grip_lo, 0, clip);
    for( int step = 0; step * 2 < size; step++ )
    {
        int const row = down ? y + size / 4 + step : y + (3 * size) / 4 - step;
        int const w = size - 2 * step - size / 2;
        if( w <= 0 )
            break;
        dbg_push_rect(ui, x + step + size / 4, row, w, DBG_RULE, th->scroll_grip_hi, 1, clip);
    }
}

/**
 * The whole bar, over `bar`, for a view of `view_px` into `content_px`.
 *
 * Draws nothing when the content fits: a bar with a full-length grip is a
 * control that cannot do anything, and the reference hides it the same way
 * (`if_setscrollsize(0, 0, ...)`).
 */
static void
dbg_push_round(
    struct ToriRSChrome* ui, struct ToriRSChromeRect box, uint32_t color, int filled, int radius,
    struct ToriRSChromeRect clip);

static void
dbg_push_scrollbar(
    struct ToriRSChrome* ui,
    struct ToriRSChromeRect bar,
    int content_px,
    int view_px,
    int offset_px,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    struct DbgScrollGeom g;
    int const arrow = DBG_SCROLL_W;
    struct ToriRSChromeRect const inner = dbg_rect_clip(clip, bar);

    if( bar.w <= 0 || bar.h <= 0 )
        return;
    if( !dbg_scroll_geom(bar, content_px, view_px, offset_px, arrow, DBG_SCROLL_GRIP_MIN, &g) )
        return;

    if( th->corner > 0 )
    {
        struct ToriRSChromeRect const grip = { bar.x + bar.w - DBG_PX(4), g.grip_y, DBG_PX(4),
                                               g.grip_h };

        dbg_push_round(ui, grip, th->scroll_grip, 1, grip.w / 2, inner);
        return;
    }

    /* Track first, then the grip over it, then the arrows -- draw order as
     * ~script31 creates them. */
    if( th->skin_dropdown && dbg_skin_has(ui, TORIRS_CHROME_SKIN_SCROLL_TRACK) )
        dbg_push_sprite_box(
            ui, bar.x, g.track_y, bar.w, g.track_h, TORIRS_CHROME_SKIN_SCROLL_TRACK, inner);
    else
        dbg_push_rect(ui, bar.x, g.track_y, bar.w, g.track_h, th->scroll_track, 1, inner);

    if( th->skin_dropdown && dbg_skin_has(ui, TORIRS_CHROME_SKIN_SCROLL_GRIP_MID) )
    {
        /* The middle stretched over the WHOLE grip and the caps laid on its
         * ends, not three pieces butted together. That is ~script31's order,
         * and it is what keeps a 10px grip -- shorter than its own two caps --
         * looking like a grip instead of like two overlapping stubs. */
        dbg_push_sprite_box(
            ui, bar.x, g.grip_y, bar.w, g.grip_h, TORIRS_CHROME_SKIN_SCROLL_GRIP_MID, inner);
        dbg_push_sprite_box(
            ui,
            bar.x,
            g.grip_y,
            bar.w,
            DBG_SCROLL_CAP_H,
            TORIRS_CHROME_SKIN_SCROLL_GRIP_TOP,
            inner);
        dbg_push_sprite_box(
            ui,
            bar.x,
            g.grip_y + g.grip_h - DBG_SCROLL_CAP_H,
            bar.w,
            DBG_SCROLL_CAP_H,
            TORIRS_CHROME_SKIN_SCROLL_GRIP_BOTTOM,
            inner);
    }
    else
    {
        /* torirs_frame.c's translate_scrollbar_v_step, steps 3..8: the body,
         * a 2px highlight down the top and the left, a shadow down the right
         * and the bottom. */
        dbg_push_rect(ui, bar.x, g.grip_y, bar.w, g.grip_h, th->scroll_grip, 1, inner);
        dbg_push_rect(ui, bar.x, g.grip_y, 2 * DBG_RULE, g.grip_h, th->scroll_grip_hi, 1, inner);
        dbg_push_rect(ui, bar.x, g.grip_y, bar.w, 2 * DBG_RULE, th->scroll_grip_hi, 1, inner);
        dbg_push_rect(
            ui, bar.x + bar.w - DBG_RULE, g.grip_y, DBG_RULE, g.grip_h, th->scroll_grip_lo, 1,
            inner);
        dbg_push_rect(
            ui,
            bar.x,
            g.grip_y + g.grip_h - DBG_RULE,
            bar.w,
            DBG_RULE,
            th->scroll_grip_lo,
            1,
            inner);
    }

    dbg_push_scroll_arrow(ui, bar.x, bar.y, arrow, TORIRS_CHROME_SKIN_SCROLL_UP, 0, inner);
    dbg_push_scroll_arrow(
        ui, bar.x, bar.y + bar.h - arrow, arrow, TORIRS_CHROME_SKIN_SCROLL_DOWN, 1, inner);
}

/* ---- tab strips ----------------------------------------------------------
 *
 * Tabs are laid out by PREFIX SUM rather than by width-per-tab: the left edge
 * of tab i is the scaled prefix of the captions before it, and its width is the
 * next edge minus that one. Widths computed independently and then scaled
 * accumulate one rounding error per tab, which shows up as a strip that stops a
 * few pixels short of its panel; edges from a common prefix always meet, and
 * the last one lands exactly on the end.
 *
 * Compression rather than clipping when the captions do not fit, because a tab
 * strip is a set of destinations: a tab scrolled off the end of its own strip
 * cannot be reached, where a tab squeezed to its first few letters still can.
 */

/** Natural width of one tab: its caption plus the air either side. */
static int
dbg_tab_natural(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w, int index)
{
    /* A flat tab has no box to hold its caption apart from the next one's, so
     * the air does it: twice the boxed tab's. */
    return ToriRSChrome_MeasureTextQ(
               ui->theme.font_row, ui->scale_q, dbg_option_label(ui, w, index)) +
           2 * (ui->theme.flat_controls ? DBG_PX(2 * TORIRS_CHROME_M_TAB_PAD_X) : DBG_TAB_PAD_X);
}

/** Sum of the natural widths of the tabs before `count`. */
static int
dbg_tab_prefix(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w, int count)
{
    int sum = 0;
    for( int i = 0; i < count && i < w->option_count; i++ )
        sum += dbg_tab_natural(ui, w, i);
    return sum;
}

/**
 * Box of one tab, in absolute screen pixels. Empty (w 0) for an out-of-range
 * index or a strip with no room.
 *
 * THE one answer to "where is tab i", asked by the draw and by the hit test.
 */
static struct ToriRSChromeRect
dbg_tab_rect(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w, int index)
{
    struct ToriRSChromeRect r = { 0, 0, 0, 0 };
    int total;
    int x0;
    int x1;

    if( index < 0 || index >= w->option_count || w->w <= 0 )
        return r;
    total = dbg_tab_prefix(ui, w, w->option_count);
    if( total <= 0 )
        return r;

    if( total <= w->w )
    {
        x0 = dbg_tab_prefix(ui, w, index);
        x1 = x0 + dbg_tab_natural(ui, w, index);
    }
    else
    {
        x0 = dbg_tab_prefix(ui, w, index) * w->w / total;
        x1 = dbg_tab_prefix(ui, w, index + 1) * w->w / total;
        if( x1 - x0 < DBG_TAB_MIN_W )
            x1 = x0 + DBG_TAB_MIN_W;
    }
    r.x = w->x + x0;
    r.y = w->y;
    r.w = x1 - x0;
    r.h = w->h;
    return r;
}

/** Tab under a point, or -1. */
static int
dbg_tab_at(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w, int x, int y)
{
    for( int i = 0; i < w->option_count; i++ )
    {
        struct ToriRSChromeRect const r = dbg_tab_rect(ui, w, i);
        if( r.w > 0 && dbg_point_in_rect(x, y, r) )
            return i;
    }
    return -1;
}

/**
 * The strip: a rule along the bottom, and a raised box per tab.
 *
 * The SELECTED tab has no bottom rule -- that gap is what joins it to the
 * content beneath, and it is the whole of what makes a tab strip read as tabs
 * rather than as a row of buttons.
 */
static void
dbg_push_tabstrip(
    struct ToriRSChrome* ui,
    struct ToriRSChromeWidget const* w,
    int active,
    int hover_tab,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    int const base_y = w->y + w->h - DBG_RULE;
    int const text_y = dbg_row_text_baseline(ui, w->y, w->h);

    dbg_push_rect(ui, w->x, base_y, w->w, DBG_RULE, th->panel_border, 1, clip);

    for( int i = 0; i < w->option_count; i++ )
    {
        struct ToriRSChromeRect const r = dbg_tab_rect(ui, w, i);
        int const on = (i == active);
        struct ToriRSChromeRect tab_clip;
        int caption_w;
        int text_x;

        if( r.w <= 0 )
            continue;

        if( th->flat_controls )
        {
            /* Flat: bare captions on the strip's rule. No box around a tab --
             * the selected one is said by its ink and by a two-pixel line in
             * the theme's marker colour along its foot, over the rule; the
             * one under the pointer by a band behind it. */
            if( !on && i == hover_tab )
                dbg_push_rect_trans(
                    ui, r.x, r.y, r.w, r.h - DBG_RULE, th->row_hover, 1, th->row_hover_trans, clip);
            if( on )
                dbg_push_rect(
                    ui, r.x, r.y + r.h - DBG_PX(2), r.w, DBG_PX(2), th->tab_marker, 1, clip);
        }
        else
        {
            /* An unselected tab is a veil over the panel body, so the tabs read
             * as part of the same surface; the selected one is the body itself,
             * unveiled, continuing into the content below. */
            if( !on )
                dbg_push_rect_trans(
                    ui, r.x, r.y, r.w, r.h, th->dropdown_veil, 1,
                    i == hover_tab ? th->dropdown_row_trans_hover : th->dropdown_band_trans, clip);

            dbg_push_rect(ui, r.x, r.y, DBG_RULE, r.h, th->panel_border, 1, clip);
            dbg_push_rect(ui, r.x, r.y, r.w, DBG_RULE, th->panel_border, 1, clip);
            if( i == w->option_count - 1 )
                dbg_push_rect(
                    ui, r.x + r.w - DBG_RULE, r.y, DBG_RULE, r.h, th->panel_border, 1, clip);
            /* Erase the base rule under the selected tab -- see the note above. */
            if( on )
                dbg_push_rect(
                    ui, r.x + DBG_RULE, base_y, r.w - 2 * DBG_RULE, DBG_RULE, th->panel_body, 1,
                    clip);
        }

        /* Captions are clipped to their own tab so a compressed strip cuts the
         * text at the tab's edge instead of running it under its neighbour. */
        tab_clip = dbg_rect_clip(clip, r);
        caption_w = ToriRSChrome_MeasureTextQ(
            ui->theme.font_row, ui->scale_q, dbg_option_label(ui, w, i));
        text_x = r.w > caption_w ? r.x + (r.w - caption_w) / 2 : r.x + DBG_RULE;
        dbg_push_text(
            ui,
            text_x,
            text_y,
            dbg_option_label(ui, w, i),
            on ? th->text : (i == hover_tab ? th->text_hover : th->text_dim),
            ui->theme.font_row,
            0,
            tab_clip);
    }
}

/*
 * The interfaces' own panel frame, as a nine-slice.
 *
 * The border the gameframe's popout strip draws around the panels that mount
 * in it -- which is what the plugin window wears so it reads as the game's own
 * furniture rather than as a developer overlay.
 *
 * Nine pieces and not one stretched box, because the corners are ROUNDED: the
 * outer pixel of each 3x3 corner is transparent, so a single sprite stretched
 * over the panel would smear that transparency down both edges. Corners blit
 * at DBG_FRAME_CORNER square, edges stretch along their runs at DBG_FRAME, and no centre is
 * deliberately not drawn -- the panel's own tile is already under it, and a
 * flat brown painted over the parchment is the frame erasing the surface it
 * frames.
 *
 * Nothing is drawn at all when the build has no frame in its skin: a panel
 * with a border that half arrived is worse than one with none, so the whole
 * frame is gated on its TOP_LEFT piece and the rest are asserted rather than
 * tested (they are baked together or not at all).
 */
static void
dbg_push_frame(struct ToriRSChrome* ui, struct ToriRSChromeRect box, struct ToriRSChromeRect clip)
{
    int const rail = DBG_FRAME;
    int const c = DBG_FRAME_CORNER;
    int const mid_w = box.w - 2 * c;
    int const mid_h = box.h - 2 * c;
    /* The far corners' origins, and the far rails'. Two different insets,
     * because a corner is a 32-wide tile and a rail is 6 thick. */
    int const corner_r = box.x + box.w - c;
    int const corner_b = box.y + box.h - c;
    int const rail_r = box.x + box.w - rail;
    int const rail_b = box.y + box.h - rail;

    if( !dbg_skin_has(ui, TORIRS_CHROME_SKIN_FRAME_TOP_LEFT) )
        return;
    /* A panel narrower or shorter than two of its own corners has no edge run
     * to stretch, and the corners OVERLAP -- which is not a degenerate case to
     * guard against but what the 42px-wide popout strip does with this very
     * art. They still read as a frame; the run is simply gone. */
    dbg_push_sprite_box(ui, box.x, box.y, c, c, TORIRS_CHROME_SKIN_FRAME_TOP_LEFT, clip);
    dbg_push_sprite_box(ui, corner_r, box.y, c, c, TORIRS_CHROME_SKIN_FRAME_TOP_RIGHT, clip);
    dbg_push_sprite_box(ui, box.x, corner_b, c, c, TORIRS_CHROME_SKIN_FRAME_BOTTOM_LEFT, clip);
    dbg_push_sprite_box(ui, corner_r, corner_b, c, c, TORIRS_CHROME_SKIN_FRAME_BOTTOM_RIGHT, clip);
    if( mid_w > 0 )
    {
        dbg_push_sprite_box(
            ui, box.x + c, box.y, mid_w, rail, TORIRS_CHROME_SKIN_FRAME_TOP, clip);
        dbg_push_sprite_box(
            ui, box.x + c, rail_b, mid_w, rail, TORIRS_CHROME_SKIN_FRAME_BOTTOM, clip);
    }
    if( mid_h > 0 )
    {
        dbg_push_sprite_box(
            ui, box.x, box.y + c, rail, mid_h, TORIRS_CHROME_SKIN_FRAME_LEFT, clip);
        dbg_push_sprite_box(
            ui, rail_r, box.y + c, rail, mid_h, TORIRS_CHROME_SKIN_FRAME_RIGHT, clip);
    }
}

/**
 * Does this panel wear the nine-slice frame?
 *
 * Asked, rather than reading `framed` at each of the half-dozen sites that
 * need the panel's border thickness: a build that baked no frame must lay the
 * panel out at the 1px rail it is actually going to draw, or its content sits
 * three pixels in from an edge that is not there.
 */
static int
dbg_panel_is_framed(struct ToriRSChrome const* ui, struct ToriRSChromePanel const* p)
{
    return p->framed && dbg_skin_has(ui, TORIRS_CHROME_SKIN_FRAME_TOP_LEFT);
}

/*
 * The chrome a SETTINGS FIELD wears: a tiled body under a near-black frame with
 * a grey inset one pixel inside it.
 *
 * script_3850 verbatim, and shared because the reference shares it: a dropdown
 * button and a text input on the settings page are the SAME box -- tiled
 * graphic_297, an 0x0e0e0c outline, an 0x474745 inset -- and differ only in
 * what goes inside. A text input drawn as a flat rectangle instead is the one
 * thing that made this chrome not look like the game's.
 */
/** A rect with round corners. */
static void
dbg_push_round(
    struct ToriRSChrome* ui,
    struct ToriRSChromeRect box,
    uint32_t color,
    int filled,
    int radius,
    struct ToriRSChromeRect clip)
{
    int const before = ui->prim_count;

    dbg_push_rect(ui, box.x, box.y, box.w, box.h, color, filled, clip);
    if( ui->prim_count > before )
        ui->prims[ui->prim_count - 1].radius = radius;
}

/** A sliding switch: lit and to the right when it is on. */
static void
dbg_push_switch(
    struct ToriRSChrome* ui,
    int x,
    int y,
    int on,
    int hovered,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    int const inset = DBG_PX(3);
    struct ToriRSChromeRect track = { x, y, DBG_TOGGLE_W, DBG_TOGGLE_H };
    struct ToriRSChromeRect knob = { 0, y + inset, DBG_TOGGLE_H - 2 * inset,
                                     DBG_TOGGLE_H - 2 * inset };

    knob.x = on ? x + track.w - inset - knob.w : x + inset;
    if( on )
        dbg_push_round(ui, track, th->accent, 1, track.h / 2, clip);
    else
        dbg_push_round(
            ui, track, hovered ? th->outline_hover : th->check_box, 0, track.h / 2, clip);
    dbg_push_round(ui, knob, on ? th->check_mark : th->text_dim, 1, knob.h / 2, clip);
}

static void
dbg_push_field_chrome(
    struct ToriRSChrome* ui,
    struct ToriRSChromeRect box,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    struct ToriRSChromeRect const inside = dbg_rect_clip(clip, box);

    /* A round field is one plate and one hairline. */
    if( th->corner > 0 )
    {
        dbg_push_round(ui, box, th->input_bg, 1, DBG_PX(th->corner), clip);
        dbg_push_round(ui, box, th->dropdown_border_inner, 0, DBG_PX(th->corner), clip);
        return;
    }

    /* Flat fill first either way: the tile carries transparent pixels at its
     * edges, and tiling it straight onto the panel would show through them. */
    dbg_push_rect(ui, box.x, box.y, box.w, box.h, th->input_bg, 1, clip);
    if( th->skin_dropdown && dbg_skin_has(ui, TORIRS_CHROME_SKIN_PANEL_BODY) )
        dbg_fill_tiled(
            ui, box.x, box.y, box.w, box.h, TORIRS_CHROME_SKIN_PANEL_BODY, ui->skin_tile_w,
            ui->skin_tile_h, inside);

    dbg_push_rect(ui, box.x, box.y, box.w, box.h, th->dropdown_border, 0, clip);
    dbg_push_rect(
        ui,
        box.x + DBG_RULE,
        box.y + DBG_RULE,
        box.w - 2 * DBG_RULE,
        box.h - 2 * DBG_RULE,
        th->dropdown_border_inner,
        0,
        clip);
}

/** The active field's outline: the hairline of a round field, the inner of a
 *  square one's two. */
static void
dbg_push_field_focus(
    struct ToriRSChrome* ui, struct ToriRSChromeRect box, struct ToriRSChromeRect clip)
{
    struct ToriRSChromeTheme const* th = &ui->theme;

    if( th->corner > 0 )
        dbg_push_round(ui, box, th->input_border_focus, 0, DBG_PX(th->corner), clip);
    else
        dbg_push_rect(
            ui, box.x + DBG_RULE, box.y + DBG_RULE, box.w - 2 * DBG_RULE, box.h - 2 * DBG_RULE,
            th->input_border_focus, 0, clip);
}

/*
 * The closed dropdown button, as script_3850 builds it.
 *
 * Five pieces in this order: the panel tile, a near-black frame, a grey inset
 * one pixel inside it, the arrow sprite on the RIGHT, and the current value
 * centred in what is left. The arrow points down while the list is shut and up
 * while it is open, which in the reference is literally the same two sprites
 * the scrollbar's ends wear -- so the skin carries one pair, not two.
 *
 * The arrow's side is `script_3850`'s, read off the position modes rather than
 * guessed: it places the arrow at `cc_setposition(12, .., 2, 0)` and the value
 * at `(28, .., 2, 0)`, and IF3 x-mode 2 is `parent_w - base - self_w`, so the
 * 16-wide arrow's left edge lands exactly where the value's right edge does.
 * Arrow at the right, value in the strip beside it. (An earlier revision of
 * this drew it on the left, on the strength of the raw x values alone.)
 */
static void
dbg_push_dropdown_button(
    struct ToriRSChrome* ui,
    struct ToriRSChromeRect box,
    char const* text,
    int open,
    int hovered,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    struct ToriRSChromeRect const inside = dbg_rect_clip(clip, box);
    int const arrow = DBG_DROP_ARROW_W;
    int const arrow_slot = open ? TORIRS_CHROME_SKIN_SCROLL_UP : TORIRS_CHROME_SKIN_SCROLL_DOWN;
    int const line_box = ToriRSChrome_FontLineBoxQ(th->font_row, ui->scale_q);
    int const text_top = box.y + (box.h - line_box) / 2;
    struct ToriRSChromeRect text_clip;
    int text_x;
    int text_w;
    int shown_w;

    assert(text);
    if( box.w <= 0 || box.h <= 0 )
        return;

    dbg_push_field_chrome(ui, box, clip);

    int const arrow_x = box.x + box.w - DBG_FIELD_INSET - arrow;

    dbg_push_scroll_arrow(
        ui, arrow_x, box.y + (box.h - arrow) / 2, arrow, arrow_slot, !open, inside);

    /*
     * The value gets the strip LEFT OF THE ARROW, elided to it, and centred.
     *
     * Two things were wrong here and they compounded. The strip was measured
     * to the arrow but the value was never cut to it, so a long one ran under
     * the arrow and was sliced by the clip -- "Revision default (Mouse whe"
     * with a chevron on top of the last glyph. And the fallback for a value
     * that did not fit was to left-align it, so the same page showed two
     * values centred and four hard left, which reads as a second fault.
     *
     * Elided first, every value fits its strip, so the centring below is not
     * a special case any more: one rule, one column. @see dbg_elide_text.
     */
    text_x = box.x + DBG_FIELD_INSET;
    text_w = arrow_x - text_x;
    /* A flat field reads from its left edge, at the text field's own inset,
     * so a column of fields and selects lines its values up. */
    if( th->flat_controls )
    {
        text_x = box.x + DBG_INPUT_PAD_X;
        text_w = arrow_x - text_x;
    }
    text = dbg_elide_text(ui, th->font_row, text, text_w);
    shown_w = ToriRSChrome_MeasureTextQ(th->font_row, ui->scale_q, text);
    if( shown_w < text_w && !th->flat_controls )
        text_x += (text_w - shown_w) / 2;
    text_clip = inside;
    if( text_clip.x + text_clip.w > arrow_x )
        text_clip.w = arrow_x > text_clip.x ? arrow_x - text_clip.x : 0;
    dbg_push_text(
        ui,
        text_x,
        text_top + ToriRSChrome_FontLineHeightQ(th->font_row, ui->scale_q),
        text,
        th->dropdown_text,
        th->font_row,
        0,
        text_clip);

    /* The hover veil goes on last, over the text, because that is where
     * script_3850 creates it -- it is a translucent black rect that starts
     * invisible and drops to trans 220 on mouseover. */
    if( hovered && !open )
        dbg_push_rect_trans(
            ui,
            box.x + DBG_RULE,
            box.y + DBG_RULE,
            box.w - 2 * DBG_RULE,
            box.h - 2 * DBG_RULE,
            th->dropdown_veil,
            1,
            th->dropdown_hover_trans,
            clip);
}

/**
 * Grab box of a panel's resize grip: the bottom-right corner, inside the edge.
 *
 * One function, used by the draw and by the hit test, so the pixels that show
 * a grip and the pixels that take one cannot drift apart. Callers check
 * `resizable` first -- this answers for any panel, because a rect is not a
 * permission.
 */
static struct ToriRSChromeRect
dbg_grip_rect(struct ToriRSChrome const* ui, struct ToriRSChromeRect panel)
{
    struct ToriRSChromeRect r;
    r.x = panel.x + panel.w - DBG_RULE - DBG_GRIP_HIT;
    r.y = panel.y + panel.h - DBG_RULE - DBG_GRIP_HIT;
    r.w = DBG_GRIP_HIT;
    r.h = DBG_GRIP_HIT;
    return r;
}

/*
 * The resize grip: three diagonal carets nested into the bottom-right corner,
 * the corner both edges it drags meet at.
 *
 * Dots rather than solid diagonals because a diagonal line, in a display list
 * whose only shape is a rect, costs one primitive per pixel -- three full
 * eight-pixel lines would be 24 prims on every panel, against a 512-prim
 * budget shared with everything else on screen. Six 2x2 dots read as the same
 * chevrons and cost six.
 */
static void
dbg_push_grip(
    struct ToriRSChrome* ui,
    struct ToriRSChromePanel const* p,
    struct ToriRSChromeRect clip)
{
    struct ToriRSChromeRect const box = { p->x, p->y, p->w, p->h };
    struct ToriRSChromeRect const g = dbg_grip_rect(ui, box);
    /* Inside the rail and above the bottom rule: the grab box has a pixel of
     * slop on both, and the dots must not paint over either. */
    int const x1 = g.x + g.w - 2 * DBG_RULE;
    int const y1 = g.y + g.h - 2 * DBG_RULE;

    for( int j = 0; j < DBG_GRIP_LINES; j++ )
        for( int i = 0; i + j < DBG_GRIP_LINES; i++ )
            dbg_push_rect(
                ui,
                x1 - DBG_GRIP_DOT + DBG_RULE - i * DBG_GRIP_PITCH,
                y1 - DBG_GRIP_DOT + DBG_RULE - j * DBG_GRIP_PITCH,
                DBG_GRIP_DOT,
                DBG_GRIP_DOT,
                ui->theme.grip,
                1,
                clip);
}

/**
 * Does this panel show a resize grip?
 */
static int
dbg_panel_has_grip(struct ToriRSChromePanel const* p)
{
    assert(p);
    /* A collapsed panel is its title bar: nothing to pull. */
    return p->resizable && !p->collapsed;
}

/* ---- the title bar's furniture, drawn --------------------------------------
 *
 * What Close, Pop out and Dock look like where the baked art is not in use:
 * the flat theme, or a build whose skin carries none. They were three solid
 * accent-coloured squares, told apart by a notch (2026-11-09): a yellow block
 * is the loudest thing on a grey title bar and says nothing about what it
 * does. Now each is a glyph in the title's own ink, on the bar's own ground,
 * with a faint lighter backing under the pointer -- furniture, not a warning
 * light.
 *
 * Filled rects only, on a grid of square cells. A LINE prim is rasterised by
 * whichever renderer draws the list, and a diagonal eight pixels long is
 * exactly where two rasterisers disagree; a cell is the same pixels in all
 * of them, and at 2x and 3x the cells are 2 and 3 px, so the glyph is the 1x
 * glyph drawn larger rather than a thinner one.
 */

/** How see-through the backing under a hovered title-bar glyph is (0 opaque,
 *  255 invisible): the title ink, thinned to a hint. */
#define DBG_FURNITURE_HOVER_TRANS 200

/** The cell grid a title-bar glyph is drawn on: `n` cells a side, each `cell`
 *  surface px, centred in the button's box. */
struct DbgGlyphGrid
{
    int x;
    int y;
    int cell;
    int n;
};

/**
 * The grid for a button `box`: the glyph takes four sevenths of the box --
 * 8 px of the 14 px box a 1x title bar gives -- in cells of a fourteenth of
 * it, so 1x, 2x and 3x are the same 8 by 8 picture; a scale between them
 * keeps 1 px cells and gets a finer grid, which the glyphs below are written
 * to take.
 */
static struct DbgGlyphGrid
dbg_glyph_grid(struct ToriRSChromeRect box)
{
    struct DbgGlyphGrid g;

    g.cell = box.w / 14 > 1 ? box.w / 14 : 1;
    g.n = (box.w * 4 / 7) / g.cell;
    g.x = box.x + (box.w - g.n * g.cell) / 2;
    g.y = box.y + (box.h - g.n * g.cell) / 2;
    return g;
}

/** A filled run of cells: `cw` by `ch` of them from cell (cx, cy). */
static void
dbg_glyph_cells(
    struct ToriRSChrome* ui,
    struct DbgGlyphGrid const* g,
    int cx,
    int cy,
    int cw,
    int ch,
    uint32_t ink,
    struct ToriRSChromeRect clip)
{
    dbg_push_rect(
        ui, g->x + cx * g->cell, g->y + cy * g->cell, cw * g->cell, ch * g->cell, ink, 1, clip);
}

/**
 * One title-bar button with no art: `kind` is DBG_AT_CLOSE, DBG_AT_POPOUT or
 * DBG_AT_DOCK (enum DbgFurniture, the same names the hit test uses for the
 * same three boxes).
 *
 *   Close    an X, corner to corner.
 *   Pop out  "open in a window of its own": a box with its top-right corner
 *            open and an arrow leaving through it.
 *   Dock     a window outline with a filled bar along its foot: the column
 *            the panel goes back into.
 */
static void
dbg_push_flat_furniture(
    struct ToriRSChrome* ui,
    int kind,
    struct ToriRSChromeRect box,
    int hot,
    struct ToriRSChromeRect clip)
{
    struct DbgGlyphGrid const g = dbg_glyph_grid(box);
    uint32_t const ink = ui->theme.panel_title_text;
    int const n = g.n;
    int const last = n - 1;
    int const half = n / 2;

    if( hot )
        dbg_push_rect_trans(
            ui, box.x, box.y, box.w, box.h, ink, 1, DBG_FURNITURE_HOVER_TRANS, clip);

    /* A theme with an icon face draws the face's own x, external-link and
     * panel glyphs, in the same ink over the same backing; the cell glyphs
     * below are what a theme without one keeps. */
    if( dbg_theme_has_icons(ui) )
    {
        assert(kind == DBG_AT_CLOSE || kind == DBG_AT_POPOUT || kind == DBG_AT_DOCK);
        dbg_push_icon_glyph(
            ui,
            box,
            kind == DBG_AT_CLOSE    ? TORIRS_CHROME_ICON_CLOSE
            : kind == DBG_AT_POPOUT ? TORIRS_CHROME_ICON_POP_OUT
                                    : TORIRS_CHROME_ICON_DOCK,
            ink,
            clip);
        return;
    }

    if( kind == DBG_AT_CLOSE )
    {
        for( int k = 0; k < n; k++ )
        {
            dbg_glyph_cells(ui, &g, k, k, 1, 1, ink, clip);
            /* The two strokes share the middle cell of an odd grid. */
            if( last - k != k )
                dbg_glyph_cells(ui, &g, last - k, k, 1, 1, ink, clip);
        }
    }
    else if( kind == DBG_AT_POPOUT )
    {
        /* The box sits low and left, a quarter in from the top and the right,
         * so the arrow has the corner to leave through. */
        int const inset = n / 4;

        dbg_glyph_cells(ui, &g, 0, inset, 1, n - inset, ink, clip);
        dbg_glyph_cells(ui, &g, 0, last, n - inset, 1, ink, clip);
        dbg_glyph_cells(ui, &g, 0, inset, half - 1, 1, ink, clip);
        dbg_glyph_cells(ui, &g, last - inset, half + 1, 1, n - half - 1, ink, clip);
        /* The arrow: its head in the grid's top-right corner, its shaft
         * running back down into the box. */
        dbg_glyph_cells(ui, &g, half, 0, n - half, 1, ink, clip);
        dbg_glyph_cells(ui, &g, last, 0, 1, half, ink, clip);
        for( int k = 1; k <= half; k++ )
            dbg_glyph_cells(ui, &g, last - k, k, 1, 1, ink, clip);
    }
    else
    {
        int const foot = n / 3 > 1 ? n / 3 : 1;

        assert(kind == DBG_AT_DOCK);
        dbg_glyph_cells(ui, &g, 0, 0, n, 1, ink, clip);
        dbg_glyph_cells(ui, &g, 0, 0, 1, n, ink, clip);
        dbg_glyph_cells(ui, &g, last, 0, 1, n, ink, clip);
        dbg_glyph_cells(ui, &g, 0, n - foot, n, foot, ink, clip);
    }
}

/*
 * A window panel: the minimenu's chrome, body fill, an optional title bar in
 * the menu face, then one row per widget in the theme's row face.
 */
/** A WINDOW panel's measurements: what dbg_window_measure resolves before
 *  anything is placed, and the size the Build gives the panel. */
struct DbgWindowSize
{
    /** The border thickness, the header block and the bottom padding. */
    int edge;
    int head_h;
    int foot_h;
    /** The pinned tab strip (-1 none) and the band it reserves. */
    int strip;
    int strip_h;
    /** The rows' widest and their stacked height, strip excluded. */
    int content_w;
    int content_h;
    /** The panel's size: hand-set, else sized to its content; collapsed,
     *  the header block alone. */
    int w;
    int h;
};

/**
 * Measure a WINDOW panel without placing or drawing anything.
 *
 * The one derivation of a window's size, shared by dbg_build_window and by
 * dbg_attach_layout, which has to know a parent's height before the parent
 * is built so the panel attached under it can be placed in the same Build.
 * Two copies of this arithmetic is how an attached window ends up a pixel
 * off its parent's bottom on some panels and not others.
 */
static void
dbg_window_measure(
    struct ToriRSChrome const* ui,
    struct ToriRSChromePanel const* p,
    struct DbgWindowSize* out)
{
    struct DbgMenuLayout const l =
        dbg_menu_layout(ToriRSChrome_FontLineBoxQ(ui->theme.font_title, ui->scale_q), ui->scale_q);
    /*
     * The panel's own border thickness: the minimenu's hairline rail, or the
     * nine-slice frame when the panel asked for one and the build baked it.
     *
     * ONE number, read by the size, the content column, the clip, the scroll
     * column and the footer alike. Every one of those used DBG_RULE directly
     * before the frame existed, and a frame added at the draw alone would have
     * been three pixels of border painted over the first row.
     */
    int const edge = dbg_panel_is_framed(ui, p) ? DBG_FRAME : DBG_RULE;
    int widget;

    memset(out, 0, sizeof(*out));
    out->edge = edge;
    /* Distance from the panel's top edge to the first content row, borders
     * included: the black bar, the body gap under it and the separator rule --
     * the minimenu's own header block. A titleless panel has just its top
     * border. */
    out->head_h = p->title[0] ? (edge - DBG_RULE) + l.separator_y + DBG_RULE : edge;
    /* Bottom padding. A resizable panel reserves the grip's full grab box
     * instead of the usual pad, so the carets get a strip of their own: at
     * DBG_PAD_Y the grip reaches up into the last row and the two draw over
     * each other, which reads as a rendering fault rather than as a corner you
     * can pull. */
    out->foot_h = dbg_panel_has_grip(p) ? DBG_GRIP_HIT : DBG_PAD_Y;
    out->strip = -1;

    for( widget = p->first_widget; widget >= 0; widget = ui->widgets[widget].next )
    {
        int w;
        if( !dbg_widget_shown(ui, &ui->widgets[widget]) )
            continue;
        w = dbg_widget_width(ui, &ui->widgets[widget]);
        if( w > out->content_w )
            out->content_w = w;
        /*
         * The strip is PINNED, not scrolled: it sits between the header and the
         * rows, and the rows move under it. A strip counted as content would
         * scroll off the top of its own panel, and the tabs it holds are the
         * only way back to the rows that scrolled it away -- the same
         * unreachable-destination problem tab compression exists to avoid.
         */
        if( ui->widgets[widget].kind == TORIRS_CHROME_W_TABSTRIP && out->strip < 0 )
        {
            out->strip = widget;
            out->strip_h = dbg_widget_height(ui, &ui->widgets[widget]) + DBG_ROW_GAP;
            continue;
        }
        out->content_h += dbg_widget_height(ui, &ui->widgets[widget]) + DBG_ROW_GAP;
    }
    if( out->content_h > 0 )
        out->content_h -= DBG_ROW_GAP;
    if( p->title[0] )
    {
        int const tw = ToriRSChrome_MeasureTextQ(ui->theme.font_title, ui->scale_q, p->title);
        if( tw > out->content_w )
            out->content_w = tw;
    }
    if( out->content_w < DBG_MIN_CONTENT_W )
        out->content_w = DBG_MIN_CONTENT_W;

    out->w = p->fixed_w > 0 ? p->fixed_w : out->content_w + 2 * DBG_PAD_X + 2 * edge;
    /* content_h is 0 for an empty panel, so this is also the empty case: the
     * header block, the pads and the bottom border. */
    out->h = p->fixed_h > 0 ? p->fixed_h
                            : out->head_h + DBG_PAD_Y + out->strip_h + out->content_h + out->foot_h + edge;
    /* Collapsed: the header block and the bottom border, whatever height was
     * set -- the same number ToriRSChrome_PanelCollapsedHeight gives the
     * layout. */
    if( p->collapsed )
    {
        out->h = out->head_h + edge;
        out->strip = -1;
        out->strip_h = 0;
        out->content_h = 0;
    }
}

/** The height dbg_build_window will give a WINDOW panel as it stands. */
static int
dbg_window_height(struct ToriRSChrome const* ui, struct ToriRSChromePanel const* p)
{
    struct DbgWindowSize m;
    dbg_window_measure(ui, p, &m);
    return m.h;
}

/**
 * Place every attached panel under its parent, before the panels are built:
 * the parent's left edge and width, its top on the parent's bottom as the
 * parent will be built this Build (dbg_window_measure). A maximised
 * compound's child also takes the height the area leaves under the parent.
 * A child whose parent is hidden keeps the box it has. Runs inside the Build
 * so the two land in the same display list: the host never has to move the
 * child to follow the parent, and never does it a frame late.
 */
static void
dbg_attach_layout(struct ToriRSChrome* ui)
{
    for( int i = 0; i < ui->panel_count; i++ )
    {
        struct ToriRSChromePanel* c = &ui->panels[i];
        struct ToriRSChromePanel const* parent;
        struct DbgWindowSize m;

        if( c->attach_to < 0 || !c->visible )
            continue;
        assert(dbg_valid_panel(ui, c->attach_to));
        parent = &ui->panels[c->attach_to];
        if( !parent->visible )
            continue;
        dbg_window_measure(ui, parent, &m);
        if( c->x != parent->x || c->y != parent->y + m.h )
        {
            dbg_damage_add(ui, c->last_rect);
            c->x = parent->x;
            c->y = parent->y + m.h;
            dbg_change_panel(ui, i, TORIRS_CHROME_CHANGE_PANEL_RECT);
            c->dirty = 1;
        }
        if( c->fixed_w != m.w )
        {
            dbg_damage_add(ui, c->last_rect);
            c->fixed_w = m.w;
            dbg_change_panel(ui, i, TORIRS_CHROME_CHANGE_PANEL_RECT);
            c->dirty = 1;
        }
        if( parent->maximised && parent->maximise_h > 0 )
        {
            int const h = parent->maximise_h - m.h > 0 ? parent->maximise_h - m.h : 0;
            if( c->fixed_h != h )
            {
                dbg_damage_add(ui, c->last_rect);
                c->fixed_h = h;
                dbg_change_panel(ui, i, TORIRS_CHROME_CHANGE_PANEL_RECT);
                c->dirty = 1;
            }
        }
    }
}

static void
dbg_build_window(struct ToriRSChrome* ui, struct ToriRSChromePanel* p)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    struct DbgMenuLayout const l =
        dbg_menu_layout(ToriRSChrome_FontLineBoxQ(ui->theme.font_title, ui->scale_q), ui->scale_q);
    struct DbgWindowSize m;
    struct ToriRSChromeRect clip;
    int content_top;
    int content_bot;
    int overflow;
    int bar_w;
    int row_y;
    int widget;
    int strip_y;
    int edge;
    int head_y;
    int head_h;
    int foot_h;
    int strip;
    int strip_h;
    int content_h;

    dbg_window_measure(ui, p, &m);
    /* The measurements by their old names: the border (dbg_window_measure
     * says why there is ONE number), the header block, the footer, the
     * pinned strip and its band, and the rows' stacked height. */
    edge = m.edge;
    /* The minimenu header block is authored against a 1px border, so a thicker
     * one shifts the whole of it down rather than restating its arithmetic. */
    head_y = p->y + edge - DBG_RULE;
    head_h = m.head_h;
    foot_h = m.foot_h;
    strip = m.strip;
    strip_h = m.strip_h;
    content_h = m.content_h;
    p->w = m.w;
    p->h = m.h;
    /*
     * Collapsed: the header block and the bottom border, whatever height was
     * set (dbg_window_measure), and no rows: the strip and every widget lose
     * their boxes so nothing below the title is drawn or hit.
     */
    if( p->collapsed )
    {
        for( widget = p->first_widget; widget >= 0; widget = ui->widgets[widget].next )
        {
            struct ToriRSChromeWidget* w = &ui->widgets[widget];
            w->x = 0;
            w->y = 0;
            w->w = 0;
            w->h = 0;
            w->content_w = 0;
            if( w->kind == TORIRS_CHROME_W_CUSTOM || w->kind == TORIRS_CHROME_W_GRAPH )
            {
                w->custom_clip_x = 0;
                w->custom_clip_y = 0;
                w->custom_clip_w = 0;
                w->custom_clip_h = 0;
            }
        }
    }

    /*
     * The scroll window, and whether there is anything to scroll.
     *
     * Held on the panel because the bar's draw, its hit test and its drag all
     * read them, and a view height recomputed per caller is a grip that lands
     * somewhere different depending on who asked. A content-sized panel is
     * exactly as tall as its rows, so `overflow` there is always false --
     * scrolling only ever engages under a hand-set or dragged height.
     */
    p->content_h = content_h;
    /* The strip's band is taken off the view, not off the content: it is chrome
     * above the scroll window, in the same category as the title bar. */
    p->view_h = p->h - head_h - DBG_PAD_Y - strip_h - foot_h - edge;
    if( p->view_h < 0 )
        p->view_h = 0;
    overflow = p->scrollable && content_h > p->view_h;
    if( !overflow )
    {
        p->scroll_y = 0;
    }
    else
    {
        /* Clamped here rather than at the wheel, so a panel that SHRANK -- by a
         * grip drag, a tab switch, a row being removed -- cannot be left
         * scrolled past content that is no longer there. */
        int const max_scroll = content_h - p->view_h;
        if( p->scroll_y > max_scroll )
            p->scroll_y = max_scroll;
        if( p->scroll_y < 0 )
            p->scroll_y = 0;
    }
    bar_w = overflow ? DBG_SCROLL_W : 0;

    clip.x = p->x;
    clip.y = p->y;
    clip.w = p->w;
    clip.h = p->h;
    /* Flat fill first either way: the parchment carries transparent pixels at
     * its edges, and tiling it straight onto whatever was behind the panel
     * would show the world through them. */
    if( !p->hollow )
    {
        dbg_push_rect(ui, p->x, p->y, p->w, p->h, th->panel_body, 1, clip);
        if( th->skin_panel_body && dbg_skin_has(ui, TORIRS_CHROME_SKIN_PANEL_BODY) )
            dbg_fill_tiled(
                ui, p->x, p->y, p->w, p->h, TORIRS_CHROME_SKIN_PANEL_BODY, ui->skin_tile_w,
                ui->skin_tile_h, clip);
    }
    else
    {
        /* Hollow: only the band above the body and the rims around it get the
         * panel's ground; the body is the host's view, painted under us. */
        struct ToriRSChromeRect const body = dbg_panel_body_of(ui, p, p->x, p->y, p->w, p->h);
        dbg_push_rect(ui, p->x, p->y, p->w, body.y - p->y, th->panel_body, 1, clip);
        dbg_push_rect(ui, p->x, body.y, body.x - p->x, body.h, th->panel_body, 1, clip);
        dbg_push_rect(
            ui, body.x + body.w, body.y, p->x + p->w - body.x - body.w, body.h, th->panel_body, 1, clip);
        dbg_push_rect(
            ui, p->x, body.y + body.h, p->w, p->y + p->h - body.y - body.h, th->panel_body, 1, clip);
    }
    /* The frame goes on directly over the body, so the title bar and the rows
     * that follow all land INSIDE it -- and so the rounded corners have the
     * parchment behind them rather than the world. */
    if( dbg_panel_is_framed(ui, p) )
    {
        struct ToriRSChromeRect box;
        box.x = p->x;
        box.y = p->y;
        box.w = p->w;
        box.h = p->h;
        dbg_push_frame(ui, box, clip);
    }

    /*
     * The minimenu's chrome, on a window panel.
     *
     * Not "structurally the same" -- the same boxes at the same offsets, taken
     * from the same dbg_menu_layout dbg_build_menu uses (and emit_minimenu
     * before it): header bar, the body gap and separator rule under it, a
     * bottom rule, and a rail down each side starting below the separator. A
     * panel and a real game menu on screen together have to read as one
     * widget, and the two former deviations -- rails run the full height, and
     * a 1px outline around the outside -- were both visible as an edge the
     * minimenu does not have.
     *
     * The palette stays the window's own (`panel_*`) rather than the menu's:
     * the keys are separately themable so the flat developer look can keep a
     * legible grey title, and it is only the osrs theme that sets them to the
     * menu's values.
     */
    if( p->title[0] )
    {
        dbg_push_rect(
            ui,
            p->x + edge,
            head_y + DBG_RULE,
            p->w - 2 * edge,
            /* The minimenu's bar stops a pixel short of its separator and the
             * body shows between them; a flat bar runs down to the rule, so
             * the title sits on one band with one line under it. */
            th->flat_controls ? l.separator_y - DBG_RULE : l.header_bar_h,
            th->panel_title_bg,
            1,
            clip);
        /*
         * ONE pixel of lead, not two, so the DESCENDERS stay in the band.
         *
         * The band is `head_y + DBG_RULE` for `header_bar_h` rows -- 78..93 on
         * the shipped plugin window -- and this baseline was `head_y + 2 +
         * lineHeight`, which put the 'g' of "Client Settings" and "Feature
         * Flags" on row 94: panel body, in title ink (93,84,71) against body
         * (73,64,52). At ~20/255 of contrast the tail simply vanished and the
         * letter read as clipped.
         *
         * The lead moves rather than the band's height, because the band's
         * height is the header every row below is laid out from -- growing it
         * by one would slide every control on every panel down a pixel to fix
         * one descender. p12's line box is not centred on its ink, which is
         * the same reason the chrome button's caption once rode high.
         */
        dbg_push_text(
            ui,
            /* A flat title starts at the content column's own inset, over the
             * rows it names; the minimenu's sits two pixels off its bar's end. */
            p->x + edge + (th->flat_controls ? DBG_PAD_X : DBG_PX(2)),
            head_y + DBG_PX(1) + ToriRSChrome_FontLineHeightQ(ui->theme.font_title, ui->scale_q),
            p->title,
            th->panel_title_text,
            ui->theme.font_title,
            0,
            clip);
        /* The rule closing the header, where the minimenu's separator sits. */
        dbg_push_rect(
            ui,
            p->x + edge,
            head_y + l.separator_y,
            p->w - 2 * edge,
            DBG_RULE,
            th->panel_border,
            1,
            clip);

        /*
         * Close, when the panel asked for it: the interfaces' own window X.
         *
         * ONE button. There was an Ok beside it wearing the checkbox tick, and
         * a green tick is the game's answer to a QUESTION -- it belongs against
         * a setting, not in a title bar, where it read as a second unlabelled
         * copy of the Save row two inches below it.
         *
         * Drawn from the panel's LIVE box rather than last_rect: last_rect is
         * written at the end of this same build, so reading it here draws
         * nothing at all on the frame a panel first appears -- which is every
         * frame, for a panel rebuilt from scratch. dbg_panel_close_box is
         * shared with the hit test off last_rect, so the two cannot drift.
         */
        if( p->closable )
        {
            struct ToriRSChromeRect live;
            struct ToriRSChromeRect box;

            live.x = p->x;
            live.y = p->y;
            live.w = p->w;
            live.h = p->h;
            box = dbg_panel_close_box(ui, p, live);
            if( box.w > 0 )
            {
                /*
                 * The hover is IN THE ART: the two baked images are one button
                 * lit from opposite corners, so the hovered one reads as
                 * pressed in. That is also why no accent outline goes over it
                 * -- a control with two hover indications reads as selected
                 * rather than as under the cursor.
                 */
                int const hot = dbg_point_in_rect(ui->hover_x, ui->hover_y, box);
                int const slot =
                    hot ? TORIRS_CHROME_SKIN_CLOSE_OVER : TORIRS_CHROME_SKIN_CLOSE;

                if( th->skin_dropdown && dbg_skin_has(ui, slot) )
                    dbg_push_sprite_box(ui, box.x, box.y, box.w, box.h, slot, clip);
                else
                    /* No skin: the X, drawn (dbg_push_flat_furniture), so the
                     * way out exists on a build that baked no art rather than
                     * being invisible. */
                    dbg_push_flat_furniture(ui, DBG_AT_CLOSE, box, hot, clip);
            }
        }
    }
    /*
     * Pop out, when the panel asked for it: beside the Close, from the same
     * live box for the same reason, in the baked PopoutButton art (the close
     * plate stamped with a north-east arrow) -- or, with no skin, the drawn
     * "open in a window of its own" glyph: a box with an arrow leaving its
     * top-right corner.
     */
    if( p->poppable && p->title[0] )
    {
        struct ToriRSChromeRect live;
        struct ToriRSChromeRect box;

        live.x = p->x;
        live.y = p->y;
        live.w = p->w;
        live.h = p->h;
        box = dbg_panel_popout_box(ui, p, live);
        if( box.w > 0 )
        {
            int const hot = dbg_point_in_rect(ui->hover_x, ui->hover_y, box);
            int const slot = hot ? TORIRS_CHROME_SKIN_POPOUT_OVER : TORIRS_CHROME_SKIN_POPOUT;

            if( th->skin_dropdown && dbg_skin_has(ui, slot) )
                dbg_push_sprite_box(ui, box.x, box.y, box.w, box.h, slot, clip);
            else
                dbg_push_flat_furniture(ui, DBG_AT_POPOUT, box, hot, clip);
        }
    }
    /*
     * Dock, when the panel asked for it: beside the Pop out (or the Close),
     * in the baked DockButton art -- or, with no skin, a drawn window outline
     * with a bar along its foot for the column it goes back into.
     */
    if( p->dockable && p->title[0] )
    {
        struct ToriRSChromeRect live;
        struct ToriRSChromeRect box;

        live.x = p->x;
        live.y = p->y;
        live.w = p->w;
        live.h = p->h;
        box = dbg_panel_dock_box(ui, p, live);
        if( box.w > 0 )
        {
            int const hot = dbg_point_in_rect(ui->hover_x, ui->hover_y, box);
            int const slot = hot ? TORIRS_CHROME_SKIN_DOCK_OVER : TORIRS_CHROME_SKIN_DOCK;

            if( th->skin_dropdown && dbg_skin_has(ui, slot) )
                dbg_push_sprite_box(ui, box.x, box.y, box.w, box.h, slot, clip);
            else
                dbg_push_flat_furniture(ui, DBG_AT_DOCK, box, hot, clip);
        }
    }
    /* Bottom rule and the two side rails: inset a pixel, and running from the
     * separator down, exactly as dbg_build_menu draws them. A titleless panel
     * has no separator to start at, so its rails start at the top border
     * instead -- the menu never has that case, having always a title. */
    if( th->flat_controls && !dbg_panel_is_framed(ui, p) )
    {
        /* Flat: one hairline at the panel's own edge, all the way round. The
         * minimenu's rails stand a pixel in from it and stop at the title
         * bar, which is that widget's look and reads as a second border on a
         * flat panel; the edge column they leave bare is the one this takes,
         * so the content column is where it was.
         *
         * A compound (ToriRSChrome_PanelAttach) is one window: the edge its
         * two panels share is drawn by neither, so the strip above runs into
         * the rows below instead of being ruled off from them twice. */
        int const joined_above = p->attach_to >= 0 && ui->panels[p->attach_to].visible;
        int const below = dbg_attach_child(ui, (int)(p - ui->panels));
        int const joined_below = below >= 0 && ui->panels[below].visible;

        dbg_push_rect(ui, p->x, p->y, DBG_RULE, p->h, th->panel_border, 1, clip);
        dbg_push_rect(ui, p->x + p->w - DBG_RULE, p->y, DBG_RULE, p->h, th->panel_border, 1, clip);
        if( !joined_above )
            dbg_push_rect(ui, p->x, p->y, p->w, DBG_RULE, th->panel_border, 1, clip);
        if( !joined_below )
            dbg_push_rect(
                ui, p->x, p->y + p->h - DBG_RULE, p->w, DBG_RULE, th->panel_border, 1, clip);
    }
    else if( !dbg_panel_is_framed(ui, p) )
    {
        int const rail_y = p->title[0] ? l.separator_y : DBG_RULE;
        int const rail_h = p->h - rail_y - DBG_RULE;

        dbg_push_rect(
            ui,
            p->x + DBG_RULE,
            p->y + p->h - 2 * DBG_RULE,
            p->w - 2 * DBG_RULE,
            DBG_RULE,
            th->panel_border,
            1,
            clip);
        dbg_push_rect(
            ui, p->x + DBG_RULE, p->y + rail_y, DBG_RULE, rail_h, th->panel_border, 1, clip);
        dbg_push_rect(
            ui,
            p->x + p->w - 2 * DBG_RULE,
            p->y + rail_y,
            DBG_RULE,
            rail_h,
            th->panel_border,
            1,
            clip);
    }
    if( dbg_panel_has_grip(p) )
        dbg_push_grip(ui, p, clip);

    strip_y = p->y + head_h + DBG_PAD_Y;
    content_top = strip_y + strip_h;
    content_bot = p->y + p->h - foot_h - edge;
    p->content_y = content_top;

    /* The strip, before the scroll window is set up: it is drawn against the
     * panel's own clip, so the rows' tighter one never crops it. */
    if( strip >= 0 )
    {
        struct ToriRSChromeWidget* s = &ui->widgets[strip];
        struct ToriRSChromeRect strip_clip;

        s->x = p->x + edge + DBG_PAD_X;
        s->y = strip_y;
        s->w = p->w - 2 * edge - 2 * DBG_PAD_X;
        s->h = dbg_widget_height(ui, s);

        strip_clip.x = s->x;
        strip_clip.y = s->y;
        strip_clip.w = s->w;
        strip_clip.h = s->h;
        dbg_push_tabstrip(
            ui,
            s,
            p->active_tab,
            ui->hover == strip ? dbg_tab_at(ui, s, ui->hover_x, ui->hover_y) : -1,
            strip_clip);
    }

    /* The bar sits in the content column's right-hand edge, above the footer,
     * and is drawn before the rows so a row's clip can exclude its column. */
    if( overflow )
    {
        struct ToriRSChromeRect bar;
        bar.x = p->x + p->w - edge - DBG_PAD_X - bar_w;
        bar.y = content_top;
        bar.w = bar_w;
        bar.h = p->view_h;
        if( bar.h > 0 )
            dbg_push_scrollbar(ui, bar, p->content_h, p->view_h, p->scroll_y, clip);
    }

    /* Rows are clipped to the content column, so an over-long label is cut at
     * the border instead of painting over it. A scrolling panel tightens that
     * to the scroll window itself: a row half off the top would otherwise paint
     * up into the header's padding, and one half off the bottom over the grip. */
    clip.x = p->x + edge + DBG_PAD_X;
    clip.y = overflow ? content_top : p->y + head_h;
    clip.w = p->w - 2 * edge - 2 * DBG_PAD_X - bar_w;
    clip.h = overflow ? content_bot - content_top : p->h - head_h - edge;
    if( clip.w < 0 )
        clip.w = 0;
    if( clip.h < 0 )
        clip.h = 0;

    row_y = content_top - p->scroll_y;
    /* A collapsed panel's rows were zeroed above; the header is the panel. */
    for( widget = p->collapsed ? -1 : p->first_widget; widget >= 0; widget = ui->widgets[widget].next )
    {
        struct ToriRSChromeWidget* w = &ui->widgets[widget];
        int row_h;
        int row_x;
        int hovered;

        /* A custom clip belongs to this exact layout. Clear it before any of
         * the visibility exits below so a row scrolled out this build cannot
         * keep accepting pixels against last build's box. */
        if( w->kind == TORIRS_CHROME_W_CUSTOM || w->kind == TORIRS_CHROME_W_GRAPH )
        {
            w->custom_clip_x = 0;
            w->custom_clip_y = 0;
            w->custom_clip_w = 0;
            w->custom_clip_h = 0;
        }

        /* Not shown: no space, no draw -- and no stale hit box, or the widget
         * would keep taking clicks meant for the row drawn where it was. The
         * measuring loop above skipped it too; skipping in only one of the
         * two draws every later row across the bottom border. */
        if( !dbg_widget_shown(ui, w) )
        {
            w->x = 0;
            w->y = 0;
            w->w = 0;
            w->h = 0;
            w->content_w = 0;
            continue;
        }
        /* Already placed and drawn above the scroll window, and it must not
         * take a row's worth of space here as well. */
        if( widget == strip )
            continue;
        row_h = dbg_widget_height(ui, w);
        row_x = p->x + edge + DBG_PAD_X;
        hovered = ui->hover == widget;

        w->x = row_x;
        w->y = row_y;
        w->w = p->w - 2 * edge - 2 * DBG_PAD_X - bar_w;
        w->h = row_h;
        w->content_w = w->w;

        /*
         * A scrolled panel steps PAST rows outside the window rather than
         * stopping at them: the rows below one that is off the top are the
         * ones the user scrolled down to see, so `break` would empty the panel.
         * The hit box is zeroed for the same reason the dropped-row case
         * zeroes it -- an invisible row must not take clicks -- and the loop
         * still advances row_y so the rows that ARE in view land correctly.
         */
        if( overflow && (row_y + row_h <= content_top || row_y >= content_bot) )
        {
            w->w = 0;
            w->h = 0;
            row_y += row_h + DBG_ROW_GAP;
            continue;
        }

        /*
         * A row past the bottom of a hand-sized panel is GONE, not merely
         * clipped.
         *
         * The clip rect alone would stop it being drawn and leave its hit box
         * where it was, so the panel would keep taking clicks on rows nobody
         * can see -- the worst version of this, because it is invisible until
         * someone toggles a checkbox they did not know was under the cursor.
         * Zeroing the box takes the row out of the hit test too, and `break`
         * because rows only ever go downwards from here.
         *
         * Measured against the footer rather than the clip rect so a surviving
         * row cannot run under the grip. On a content-sized panel the last row
         * ends exactly on this line, so nothing is ever dropped there -- it is
         * only a hand-sized height that can cut rows off.
         */
        if( !overflow && row_y + row_h > content_bot )
        {
            for( ; widget >= 0; widget = ui->widgets[widget].next )
            {
                ui->widgets[widget].w = 0;
                ui->widgets[widget].h = 0;
            }
            break;
        }

        switch( w->kind )
        {
        case TORIRS_CHROME_W_LABEL:
            switch( w->label_style )
            {
            case TORIRS_CHROME_LABEL_HEADING:
                dbg_push_text(
                    ui,
                    row_x + (th->corner > 0 ? 0 : DBG_INPUT_PAD_X),
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->text[0] ? w->text : w->label,
                    w->color ? w->color : th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);
                if( th->corner <= 0 )
                    dbg_push_rect(
                        ui, row_x, row_y + row_h - DBG_RULE, w->w, DBG_RULE,
                        th->separator, 1, clip);
                break;

            case TORIRS_CHROME_LABEL_KEY_VALUE:
            {
                int const value_w = ToriRSChrome_MeasureTextQ(
                    ui->theme.font_row, ui->scale_q, w->text);
                int const value_x = row_x + w->w - DBG_INPUT_PAD_X - value_w;
                int const wrap_w = dbg_key_value_wrap_w(ui, w);
                int const key_h = DBG_PX(TORIRS_CHROME_M_DATA_ROW_H);

                /* A round theme's readout is a row of the page, not a card. */
                if( th->corner <= 0 )
                {
                    dbg_push_rect(
                        ui, row_x, row_y, w->w, row_h, th->textarea_bg, 1, clip);
                    dbg_push_rect(
                        ui, row_x, row_y, w->w, row_h, th->input_border, 0, clip);
                    dbg_push_rect(
                        ui,
                        row_x + DBG_RULE,
                        row_y + DBG_RULE,
                        w->w - 2 * DBG_RULE,
                        row_h - 2 * DBG_RULE,
                        th->dropdown_border_inner,
                        0,
                        clip);
                }
                if( wrap_w > 0 )
                {
                    /* Stacked: the key on its own line, the value wrapped and
                     * right-aligned on the grid rows below it -- the lines
                     * dbg_widget_height reserved. @see dbg_key_value_wrap_w. */
                    int starts[DBG_LABEL_LINES_MAX];
                    int lens[DBG_LABEL_LINES_MAX];
                    int const count = ToriRSChrome_WrapTextQ(
                        ui->theme.font_row, ui->scale_q, w->text, wrap_w, starts, lens,
                        DBG_LABEL_LINES_MAX);
                    int const top = row_y + (key_h - DBG_ROW_H) / 2;

                    dbg_push_text(
                        ui,
                        row_x + DBG_INPUT_PAD_X,
                        dbg_row_text_baseline(ui, top, DBG_ROW_H),
                        w->label,
                        th->text_dim,
                        ui->theme.font_row,
                        0,
                        clip);
                    for( int li = 0; li < count; li++ )
                    {
                        int line_w;
                        char const* line = dbg_wrap_line(ui, w->text + starts[li], lens[li]);
                        if( !line )
                            break;
                        line_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, line);
                        dbg_push_text(
                            ui,
                            row_x + w->w - DBG_INPUT_PAD_X - line_w,
                            dbg_row_text_baseline(ui, top + (li + 1) * DBG_ROW_H, DBG_ROW_H),
                            line,
                            w->color ? w->color : th->text,
                            ui->theme.font_row,
                            0,
                            clip);
                    }
                    break;
                }
                dbg_push_text(
                    ui,
                    row_x + DBG_INPUT_PAD_X,
                    dbg_row_text_baseline(ui, row_y, row_h),
                    w->label,
                    th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);
                dbg_push_text(
                    ui,
                    value_x,
                    dbg_row_text_baseline(ui, row_y, row_h),
                    w->text,
                    w->color ? w->color : th->text,
                    ui->theme.font_row,
                    0,
                    clip);
                break;
            }

            case TORIRS_CHROME_LABEL_PROGRESS:
            {
                int const percent = w->selected < 0 ? 0 : w->selected > 100 ? 100 : w->selected;
                int const detail_w = ToriRSChrome_MeasureTextQ(
                    ui->theme.font_row, ui->scale_q, w->text);
                int const track_x = row_x + DBG_INPUT_PAD_X;
                int const track_y = row_y + row_h - DBG_PX(9);
                int const track_w = w->w - 2 * DBG_INPUT_PAD_X;
                int const track_h = DBG_PX(6);

                dbg_push_rect(
                    ui, row_x, row_y, w->w, row_h, th->textarea_bg, 1, clip);
                dbg_push_rect(
                    ui, row_x, row_y, w->w, row_h, th->input_border, 0, clip);
                dbg_push_text(
                    ui,
                    row_x + DBG_INPUT_PAD_X,
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->label,
                    th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);
                if( w->text[0] )
                    dbg_push_text(
                        ui,
                        row_x + w->w - DBG_INPUT_PAD_X - detail_w,
                        dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                        w->text,
                        th->text,
                        ui->theme.font_row,
                        0,
                        clip);
                dbg_push_rect(
                    ui, track_x, track_y, track_w, track_h,
                    th->scroll_track, 1, clip);
                if( percent > 0 )
                    dbg_push_rect(
                        ui, track_x + DBG_RULE, track_y + DBG_RULE,
                        (track_w - 2 * DBG_RULE) * percent / 100,
                        track_h - 2 * DBG_RULE,
                        th->progress_fill, 1, clip);
                break;
            }

            case TORIRS_CHROME_LABEL_ERROR:
            {
                char message[TORIRS_CHROME_INPUT_MAX + TORIRS_CHROME_LABEL_MAX + 3];
                snprintf(
                    message,
                    sizeof(message),
                    "%s%s%s",
                    w->label,
                    w->label[0] && w->text[0] ? ": " : "",
                    w->text);
                dbg_push_rect(
                    ui, row_x, row_y, w->w, row_h, th->textarea_bg, 1, clip);
                dbg_push_rect(
                    ui, row_x, row_y, w->w, row_h,
                    w->color ? w->color : th->error, 0, clip);
                dbg_push_text(
                    ui,
                    row_x + DBG_INPUT_PAD_X,
                    dbg_row_text_baseline(ui, row_y, row_h),
                    message,
                    w->color ? w->color : th->error,
                    ui->theme.font_row,
                    0,
                    clip);
                break;
            }

            case TORIRS_CHROME_LABEL_PARAGRAPH:
            case TORIRS_CHROME_LABEL_PLAIN:
            default:
            {
                /*
                 * One push per WRAPPED line, at the same width the height was
                 * measured from, so the sentence and the space reserved for it
                 * cannot disagree. A row that does not wrap takes this path
                 * too: wrap_w 0 means one line and the loop runs once, which is
                 * byte for byte what the single push did. @see dbg_label_wrap_w.
                 */
                char const* const text = dbg_label_string(w);
                int const indent = w->label_style == TORIRS_CHROME_LABEL_PLAIN
                                       ? 0
                                       : DBG_INPUT_PAD_X;
                int const wrap_w = dbg_label_wrap_w(ui, w);
                uint32_t const ink = w->color ? w->color : th->text;
                int starts[DBG_LABEL_LINES_MAX];
                int lens[DBG_LABEL_LINES_MAX];
                int count;

                if( wrap_w <= 0 || !text[0] )
                {
                    dbg_push_text(
                        ui,
                        row_x + indent,
                        dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                        text,
                        ink,
                        ui->theme.font_row,
                        0,
                        clip);
                    break;
                }
                count = ToriRSChrome_WrapTextQ(
                    ui->theme.font_row, ui->scale_q, text, wrap_w, starts, lens,
                    DBG_LABEL_LINES_MAX);
                int const line_h = count > 1 ? dbg_label_line_h(ui) : DBG_ROW_H;

                for( int li = 0; li < count; li++ )
                {
                    char const* line = dbg_wrap_line(ui, text + starts[li], lens[li]);
                    if( !line )
                        break;
                    dbg_push_text(
                        ui,
                        row_x + indent,
                        dbg_row_text_baseline(
                            ui, row_y + (count > 1 ? dbg_label_pad(ui) / 2 : 0) + li * line_h, line_h),
                        line,
                        ink,
                        ui->theme.font_row,
                        0,
                        clip);
                }
                break;
            }
            }
            break;

        case TORIRS_CHROME_W_SEPARATOR:
            dbg_push_rect(
                ui, row_x, row_y + row_h / 2, w->w, DBG_RULE, th->separator, 1, clip);
            break;

        case TORIRS_CHROME_W_MODELVIEW:
        {
            /* The box always draws, sprite or not: an empty bordered well says
             * "preview goes here", where nothing at all reads as a layout
             * hole. The sprite prim carries the scene id itself; the frame
             * translator uses it in place of the skin mapping. */
            dbg_push_rect(
                ui, row_x, row_y, w->view_w + 2 * DBG_RULE, w->view_h + 2 * DBG_RULE,
                th->input_bg, 1, clip);
            dbg_push_rect(
                ui, row_x, row_y, w->view_w + 2 * DBG_RULE, w->view_h + 2 * DBG_RULE,
                ui->focus == widget ? th->input_border_focus : th->input_border, 0, clip);
            if( w->view_scene_id > 0 )
            {
                /* Clipped to the well AND the panel: the host's render may
                 * be larger than the box, and the well may be half off the
                 * fold. */
                struct ToriRSChromeRect well;
                struct ToriRSChromePrim* p2;
                well.x = row_x + DBG_RULE;
                well.y = row_y + DBG_RULE;
                well.w = w->view_w;
                well.h = w->view_h;
                p2 = dbg_prim_push_in(ui, dbg_rect_clip(clip, well));
                if( p2 )
                {
                    p2->kind = TORIRS_CHROME_PRIM_SPRITE;
                    p2->x = row_x + DBG_RULE;
                    p2->y = row_y + DBG_RULE;
                    /* A sprite of a stated size sits centred on the well
                     * (ToriRSChrome_ModelViewSetSprite), overhanging it on
                     * every side when it is larger. */
                    if( w->view_sprite_w > 0 && w->view_sprite_h > 0 )
                    {
                        p2->x += (w->view_w - w->view_sprite_w) / 2;
                        p2->y += (w->view_h - w->view_sprite_h) / 2;
                    }
                    p2->sprite_scene_id = w->view_scene_id;
                }
            }
            break;
        }

        case TORIRS_CHROME_W_CHECKBOX:
        {
            int const box_y = row_y + (row_h - DBG_CHECK_SIZE) / 2;
            int const mark = ToriRSChrome_CheckSlot(ui->check_style, w->checked);
            /*
             * The game's own art, not a box with a blob in it.
             *
             * Every boolean in this client's interfaces is a pair of sprites
             * -- there is no DRAWN checkbox anywhere in the cache to imitate.
             * There are two such pairs, and which one this instance wears is
             * ToriRSChrome_SetCheckStyle's answer: the settings page's tick
             * and cross, or the journals' bordered well. Note that the tick
             * style's OFF is a red cross and not an ABSENCE -- an unticked box
             * says "nothing here yet", a red cross says "off", and the second
             * is what a settings row means. The well style says it the other
             * way, which is why the two are a choice and not a fallback.
             */
            if( th->switches )
                /* The question reads from the left, its answer stands at the
                 * right, as on a roster row. */
                dbg_push_switch(
                    ui, row_x + w->w - DBG_TOGGLE_W, row_y + (row_h - DBG_TOGGLE_H) / 2,
                    w->checked, hovered, clip);
            else if( th->skin_dropdown && dbg_skin_has(ui, mark) )
            {
                dbg_push_sprite_box(
                    ui, row_x, box_y, DBG_CHECK_SIZE, DBG_CHECK_SIZE, mark, clip);
            }
            else if( th->flat_controls )
            {
                /* Flat: the ticked box is FILLED with the accent and carries
                 * the tick in `check_mark`; the empty one is a well with a
                 * hairline. The state is the fill, so it reads at a glance
                 * down a column, and the pointer only brightens the edge. */
                struct ToriRSChromeRect box;
                box.x = row_x;
                box.y = box_y;
                box.w = DBG_CHECK_SIZE;
                box.h = DBG_CHECK_SIZE;
                dbg_push_rect(
                    ui, box.x, box.y, box.w, box.h, w->checked ? th->accent : th->input_bg, 1,
                    clip);
                dbg_push_rect(
                    ui, box.x, box.y, box.w, box.h,
                    hovered ? th->outline_hover : (w->checked ? th->accent : th->check_box), 0,
                    clip);
                if( w->checked && dbg_theme_has_icons(ui) )
                    dbg_push_icon_glyph(ui, box, TORIRS_CHROME_ICON_CHECK, th->check_mark, clip);
                else if( w->checked )
                    dbg_push_rect(
                        ui, box.x + DBG_PX(4), box.y + DBG_PX(4), box.w - DBG_PX(8),
                        box.h - DBG_PX(8), th->check_mark, 1, clip);
            }
            else
            {
                dbg_push_rect(
                    ui, row_x, box_y, DBG_CHECK_SIZE, DBG_CHECK_SIZE, th->input_bg, 1, clip);
                dbg_push_rect(
                    ui,
                    row_x,
                    box_y,
                    DBG_CHECK_SIZE,
                    DBG_CHECK_SIZE,
                    hovered ? th->outline_hover : th->check_box,
                    0,
                    clip);
                if( w->checked )
                    dbg_push_rect(
                        ui,
                        row_x + DBG_PX(2),
                        box_y + DBG_PX(2),
                        DBG_CHECK_SIZE - DBG_PX(4),
                        DBG_CHECK_SIZE - DBG_PX(4),
                        th->check_mark,
                        1,
                        clip);
            }
            dbg_push_text(
                ui,
                th->switches ? row_x : row_x + DBG_CHECK_SIZE + DBG_CHECK_GAP,
                dbg_row_text_baseline(ui, row_y, row_h),
                w->label,
                hovered ? th->text_hover : (w->color ? w->color : th->text),
                ui->theme.font_row,
                0,
                clip);
            break;
        }

        case TORIRS_CHROME_W_LISTROW:
        {
            if( w->row_locked && !w->row_action )
            {
                struct ToriRSChromeRect action_clip = clip;
                int const text_w = w->w - 2 * DBG_INPUT_PAD_X;

                dbg_push_rect(
                    ui, row_x, row_y, w->w, row_h, th->textarea_bg, 1, clip);
                dbg_push_rect(
                    ui, row_x, row_y, w->w, row_h,
                    hovered ? th->outline_hover : th->input_border, 0, clip);
                dbg_push_rect(
                    ui,
                    row_x + DBG_RULE,
                    row_y + DBG_RULE,
                    w->w - 2 * DBG_RULE,
                    row_h - 2 * DBG_RULE,
                    th->dropdown_border_inner,
                    0,
                    clip);
                action_clip.x += DBG_INPUT_PAD_X;
                if( action_clip.w > text_w )
                    action_clip.w = text_w > 0 ? text_w : 0;
                dbg_push_text(
                    ui,
                    row_x + DBG_INPUT_PAD_X,
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->label,
                    hovered ? th->text_hover : th->text_dim,
                    ui->theme.font_row,
                    0,
                    action_clip);
                if( w->text[0] )
                    dbg_push_text(
                        ui,
                        row_x + DBG_INPUT_PAD_X,
                        dbg_row_text_baseline(
                            ui, row_y + DBG_ROW_H, DBG_ROW_H),
                        w->text,
                        th->text,
                        ui->theme.font_row,
                        0,
                        action_clip);
                break;
            }
            /* Right-to-left: the switch is pinned to the row's right edge, the
             * settings affordance sits inside it, and the name gets what is
             * left. Pinned rather than flowed so a column of rows lines its
             * controls up regardless of how long the names are. */
            int const tog_x = row_x + w->w - (w->row_locked ? 0 : DBG_TOGGLE_W);
            int const tog_y = row_y + (row_h - DBG_TOGGLE_H) / 2;
            int const icon_x = tog_x - DBG_ROW_ICON_GAP - DBG_ROW_ICON;
            int const icon_y = row_y + (row_h - DBG_ROW_ICON) / 2;
            int const name_w =
                (w->row_action ? icon_x : tog_x) - DBG_ROW_NAME_GAP - row_x;
            struct ToriRSChromeRect name_clip = clip;

            /* The name, clipped to its own column so a long one stops at the
             * furniture instead of running under it. */
            if( name_clip.w > name_w )
                name_clip.w = name_w > 0 ? name_w : 0;
            dbg_push_text(
                ui,
                row_x,
                dbg_row_text_baseline(ui, row_y, row_h),
                w->label,
                hovered ? th->text_hover : (w->color ? w->color : th->text),
                ui->theme.font_row,
                0,
                name_clip);

            /* The settings affordance: three dots in a settings-field well.
             *
             * Dots rather than a gear because the baked faces carry no glyph
             * for one and the display list's only shape is a rect -- three of
             * them read as "there is more here", which is the whole message.
             *
             * The well is dbg_push_field_chrome, the SAME box every other
             * pressable thing in this chrome wears, not a flat rect with a
             * border. It used to be the latter, and a black box edged in brown
             * beside a column of tiled, twice-framed fields is the one piece
             * on the row that did not read as part of the interface.
             *
             * The dots are the FIELD's ink (input_text), not the panel's dim
             * label colour. They used to be text_dim, which in the reference
             * theme is script_3850's 0xff981f -- the colour of a row LABEL, on
             * a body tile a shade off the panel's own brown. Orange on brown
             * inside an orange-lit frame is three colours that all sit within
             * a few steps of each other, and the control came out as a smudge.
             * Ink belongs to the box it is inside; the well is a field, so its
             * dots are what a field writes with, and the hover moves them with
             * the outline rather than leaving them behind. */
            if( w->row_action )
            {
                struct ToriRSChromeRect well;
                well.x = icon_x;
                well.y = icon_y;
                well.w = DBG_ROW_ICON;
                well.h = DBG_ROW_ICON;
                dbg_push_field_chrome(ui, well, clip);
                if( hovered )
                    dbg_push_rect(
                        ui, icon_x, icon_y, DBG_ROW_ICON, DBG_ROW_ICON, th->outline_hover, 0,
                        clip);
                for( int d = 0; d < 3; d++ )
                    dbg_push_rect(
                        ui,
                        icon_x + DBG_DOT_INSET + d * DBG_DOT_PITCH,
                        icon_y + DBG_ROW_ICON / 2 - DBG_RULE,
                        DBG_DOT,
                        DBG_DOT,
                        hovered ? th->outline_hover : th->input_text,
                        1,
                        clip);
            }

            /* A locked row has no second state, so it has no switch: nothing
             * below draws and nothing above reserved the column for it. */
            if( w->row_locked )
                break;

            /* The switch: a well with the knob at the end its state names, lit
             * in the interfaces' own on/off green when it is on. */
            int const tog_mark = ToriRSChrome_CheckSlot(ui->check_style, w->checked);
            /*
             * The same tick/cross a checkbox wears, not a sliding switch.
             *
             * A slider is a foreign idiom here -- this game has no such
             * control anywhere -- and the row is asking the same on/off
             * question a settings checkbox asks, so it should look like one.
             * The 24x12 hit box is kept and the art right-aligned inside it at
             * whatever size its style is: the slack falls between the sprite
             * and the row's settings affordance, where nothing is drawn anyway.
             */
            if( th->switches )
                dbg_push_switch(ui, tog_x, tog_y, w->checked, hovered, clip);
            else if( th->skin_dropdown && dbg_skin_has(ui, tog_mark) )
            {
                dbg_push_sprite_box(
                    ui,
                    tog_x + DBG_TOGGLE_W - DBG_CHECK_SIZE,
                    row_y + (row_h - DBG_CHECK_SIZE) / 2,
                    DBG_CHECK_SIZE,
                    DBG_CHECK_SIZE,
                    tog_mark,
                    clip);
            }
            else
            {
                dbg_push_rect(
                    ui, tog_x, tog_y, DBG_TOGGLE_W, DBG_TOGGLE_H, th->input_bg, 1, clip);
                dbg_push_rect(
                    ui, tog_x, tog_y, DBG_TOGGLE_W, DBG_TOGGLE_H,
                    hovered ? th->outline_hover : th->check_box, 0, clip);
                dbg_push_rect(
                    ui,
                    w->checked ? tog_x + DBG_TOGGLE_W - DBG_TOGGLE_H + DBG_PX(1)
                               : tog_x + DBG_PX(1),
                    tog_y + DBG_PX(1),
                    DBG_TOGGLE_H - DBG_PX(2),
                    DBG_TOGGLE_H - DBG_PX(2),
                    w->checked ? th->check_mark : th->scroll_grip,
                    1,
                    clip);
            }
            break;
        }

        /*
         * A button, and the command row that is the same thing by another name.
         *
         * Both wear the settings field box with the caption centred in it,
         * which is how the reference draws a pressable row -- script_3850's own
         * Save is exactly this shape. A MENUITEM in a WINDOW panel is a
         * command, so it is drawn as one; the menu-style panel draws its own
         * rows elsewhere (dbg_build_menu) and is untouched by this.
         *
         * The box is DBG_LABEL_W wide -- the label column's width, not the
         * caption's. Caption-width was the old behaviour and it makes a column
         * of buttons ragged, with Save and Revert two different sizes because
         * their words are; the label column is the one measure in the panel
         * every other row is already aligned to.
         */
        case TORIRS_CHROME_W_MENUITEM:
        case TORIRS_CHROME_W_BUTTON:
        {
            char const* const whole_caption = w->text[0] ? w->text : w->label;
            char const* caption = whole_caption;
            int const box_w = !w->button_fill && DBG_LABEL_W < w->w ? DBG_LABEL_W : w->w;
            /* An unavailable button answers to nothing the pointer does: no
             * accent under it, no caption nudge, dim ink. The same vocabulary
             * a disabled option in the dropdown list is drawn with. */
            int const usable = !w->disabled;
            int const lit = hovered && usable;
            int const pressed = ui->press == widget && lit;
            int const nudge = pressed ? DBG_RULE : 0;
            /* A BUTTON's chord is a keycap right-aligned inside the plate (the
             * workbench design's section 15). The caption is measured against
             * what is LEFT of the plate and elided when it does not fit there,
             * so a long caption ends in dots beside the key instead of running
             * under it. A MENUITEM in a window has no chord slot. */
            char const* chord =
                w->kind == TORIRS_CHROME_W_BUTTON && w->chord[0] ? w->chord : NULL;
            int const cap_inset = DBG_PX(TORIRS_CHROME_M_KEYCAP_INSET);
            /* A chord wider than the plate's inside is cut at the plate, never
             * drawn past it onto the next column. */
            int const cap_room = box_w - 2 * cap_inset;
            int const cap_want = chord ? dbg_keycap_width(ui, chord) : 0;
            int const cap_w = cap_want < cap_room ? cap_want : cap_room;
            int const cap_x = row_x + box_w - cap_inset - cap_w;
            int const track_x = chord ? row_x + DBG_INPUT_PAD_X : row_x;
            int const track_w =
                chord ? cap_x - DBG_PX(TORIRS_CHROME_M_KEYCAP_GAP) - track_x : box_w;
            int caption_w;
            struct ToriRSChromeRect box;

            /* Without a chord a caption that fits is centred on the whole
             * plate, as it always was; one that does not is elided to the
             * plate less its text inset rather than clipped mid-glyph. With
             * one, the track left of the key is what it is measured against,
             * and a key that leaves no track leaves no caption. */
            if( chord )
                caption = track_w > 0 ? dbg_elide_text(ui, ui->theme.font_row, caption, track_w)
                                      : "";
            else if( ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, caption) > box_w )
                caption = dbg_elide_text(
                    ui, ui->theme.font_row, caption, box_w - 2 * DBG_INPUT_PAD_X);
            /* What the plate cut is the tooltip's to say whole. */
            w->caption_cut = caption != whole_caption;
            caption_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, caption);

            box.x = row_x;
            box.y = row_y;
            box.w = box_w;
            box.h = row_h;
            if( th->flat_controls )
            {
                /* Flat: a plate of its own colour, not the field's well -- a
                 * button beside a text field has to read as the thing you
                 * press, not as a second field. It lightens under the pointer
                 * and fills `button_bg_checked` while held (or checked); no
                 * outline is recoloured. */
                dbg_push_round(
                    ui, box,
                    !usable                  ? th->button_bg
                    : pressed || w->checked ? th->button_bg_checked
                    : lit                   ? th->button_bg_hover
                                            : th->button_bg,
                    1, DBG_PX(th->corner), clip);
                dbg_push_round(ui, box, th->button_border, 0, DBG_PX(th->corner), clip);
            }
            else
            {
                dbg_push_field_chrome(ui, box, clip);
                if( lit )
                    dbg_push_rect(ui, row_x, row_y, box_w, row_h, th->outline_hover, 0, clip);
            }
            if( chord )
            {
                /* Sized from the row, never the other way round: the row stays
                 * one grid row tall with or without a key in it. */
                struct ToriRSChromeRect cap;
                cap.x = cap_x;
                cap.y = row_y + cap_inset;
                cap.w = cap_w;
                cap.h = row_h - 2 * cap_inset;
                dbg_push_keycap(
                    ui,
                    cap,
                    chord,
                    usable ? th->keycap_text : th->text_dim,
                    dbg_rect_clip(clip, box));
            }
            dbg_push_text(
                ui,
                /* A pressed button shifts its caption a pixel down and right --
                 * the whole of what makes the press read as a press. */
                track_x + (track_w - caption_w) / 2 + nudge,
                dbg_row_text_baseline(ui, row_y, row_h) + nudge,
                caption,
                !usable ? th->text_dim
                        : (lit ? th->text_hover : (w->color ? w->color : th->text)),
                ui->theme.font_row,
                0,
                dbg_rect_clip(clip, box));
            /* The hit box is the drawn box, not the whole row: the empty strip
             * beside a button must not press it. */
            w->w = box_w;
            break;
        }

        /* TORIRS_CHROME_W_TABSTRIP is not reachable here: the panel's one strip is
         * placed and drawn above, and a second one is skipped as a row with
         * nothing to draw rather than laid out as a second strip. */

        case TORIRS_CHROME_W_DROPDOWN:
        {
            int const label_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label);
            int const box_x = row_x + dbg_row_box_offset(ui, w);
            int const box_y = row_y + dbg_row_box_top(ui, w);
            int const box_h = row_h - dbg_row_box_top(ui, w);
            int const box_w = row_x + w->w - box_x;
            int const open = ui->dropdown_open == widget;
            char const* shown = dbg_option_label(ui, w, w->selected);
            struct ToriRSChromeRect box;

            if( label_w > 0 )
                dbg_push_text(
                    ui,
                    row_x,
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->label,
                    w->color ? w->color : th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);
            if( box_w <= 0 )
                break;

            box.x = box_x;
            box.y = box_y;
            box.w = box_w;
            box.h = box_h;
            dbg_push_dropdown_button(ui, box, shown, open, hovered, clip);
            break;
        }

        case TORIRS_CHROME_W_TEXTINPUT:
        {
            int const label_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label);
            int const box_x = row_x + dbg_row_box_offset(ui, w);
            int const box_y = row_y + dbg_row_box_top(ui, w);
            int const box_h = row_h - dbg_row_box_top(ui, w);
            int const box_w = row_x + w->w - box_x;
            int const focused = ui->focus == widget;
            struct ToriRSChromeRect inner;
            int caret_px;
            int scroll = 0;
            int text_x;

            if( label_w > 0 )
                dbg_push_text(
                    ui,
                    row_x,
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->label,
                    w->color ? w->color : th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);
            if( box_w <= 0 )
                break;

            {
                /* The same box a dropdown button wears -- see
                 * dbg_push_field_chrome. Focus is a third outline INSIDE the
                 * inset rather than a recolour of it: the reference's frame is
                 * two fixed colours, and swapping one for yellow would be a
                 * focused field that no longer reads as the same control. */
                struct ToriRSChromeRect field;
                field.x = box_x;
                field.y = box_y;
                field.w = box_w;
                field.h = box_h;
                dbg_push_field_chrome(ui, field, clip);
                if( focused )
                    dbg_push_field_focus(ui, field, clip);
            }

            /* Scroll the content so the caret stays inside the box — the
             * classic single-line edit behaviour. */
            inner.x = box_x + DBG_INPUT_PAD_X;
            inner.y = box_y + DBG_RULE;
            inner.w = box_w - 2 * DBG_INPUT_PAD_X;
            inner.h = box_h - 2 * DBG_RULE;
            if( inner.w < 0 )
                inner.w = 0;
            caret_px = dbg_measure_prefix(ui->theme.font_row, ui->scale_q, w->text, w->caret);
            if( caret_px > inner.w )
                scroll = caret_px - inner.w;
            text_x = inner.x - scroll;

            /* All selected: the band behind the content, the caret's height. */
            if( focused && ui->select_all )
                dbg_push_selection(
                    ui,
                    text_x,
                    box_y + DBG_FIELD_INSET,
                    ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->text),
                    box_h - 2 * DBG_FIELD_INSET,
                    inner);
            dbg_push_text(
                ui,
                text_x,
                dbg_row_text_baseline(ui, box_y, box_h),
                w->text,
                th->input_text,
                ui->theme.font_row,
                0,
                inner);
            if( focused && ui->caret_visible )
                dbg_push_rect(
                    ui,
                    text_x + caret_px,
                    box_y + DBG_FIELD_INSET,
                    DBG_RULE,
                    box_h - 2 * DBG_FIELD_INSET,
                    th->input_text,
                    1,
                    inner);
            break;
        }

        case TORIRS_CHROME_W_TEXTAREA:
        {
            /*
             * The cache's own multiline field, as ~script7210 builds one: a
             * flat 0x372e22 body -- NOT the tradebacking a one-line field
             * wears, because a mostly-empty tiled box reads as a hole in the
             * panel -- inside ~script715's two-colour frame, with the caption
             * on a line of its own above rather than in the label column.
             */
            struct ToriRSChromeRect const box = dbg_textarea_box(ui, w);
            struct ToriRSChromeRect const inner = dbg_textarea_inner(ui, box);
            struct ToriRSChromeRect const text_clip = dbg_rect_clip(clip, inner);
            int const focused = ui->focus == widget;
            int const rows = dbg_textarea_rows(w);
            int const line_h = dbg_textarea_line_h(ui);
            int const ascent = ToriRSChrome_FontLineHeightQ(ui->theme.font_row, ui->scale_q);
            int starts[DBG_TEXTAREA_LINES_MAX];
            int lens[DBG_TEXTAREA_LINES_MAX];
            int count;

            if( w->label[0] )
                dbg_push_text(
                    ui,
                    row_x,
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->label,
                    w->color ? w->color : th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);
            if( box.w <= 0 || inner.w <= 0 )
                break;

            dbg_push_rect(ui, box.x, box.y, box.w, box.h, th->textarea_bg, 1, clip);
            dbg_push_rect(ui, box.x, box.y, box.w, box.h, th->dropdown_border, 0, clip);
            dbg_push_rect(
                ui,
                box.x + DBG_RULE,
                box.y + DBG_RULE,
                box.w - 2 * DBG_RULE,
                box.h - 2 * DBG_RULE,
                focused ? th->input_border_focus : th->dropdown_border_inner,
                0,
                clip);

            count = dbg_textarea_wrap(ui, w, starts, lens);
            for( int li = w->scroll; li < count && li - w->scroll < rows; li++ )
            {
                char const* line = dbg_wrap_line(ui, w->text + starts[li], lens[li]);
                if( !line )
                    break;
                /* All selected: a band behind every line on screen. */
                if( focused && ui->select_all )
                    dbg_push_selection(
                        ui,
                        inner.x,
                        inner.y + (li - w->scroll) * line_h,
                        ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, line),
                        line_h,
                        text_clip);
                dbg_push_text(
                    ui,
                    inner.x,
                    inner.y + (li - w->scroll) * line_h + ascent,
                    line,
                    th->input_text,
                    ui->theme.font_row,
                    0,
                    text_clip);
            }
            if( focused && ui->caret_visible )
            {
                int const cl = dbg_textarea_line_of(starts, lens, count, w->caret);
                if( cl >= w->scroll && cl - w->scroll < rows )
                    dbg_push_rect(
                        ui,
                        inner.x +
                            dbg_textarea_col_px(ui, w, starts[cl], w->caret - starts[cl]),
                        inner.y + (cl - w->scroll) * line_h,
                        DBG_RULE,
                        line_h,
                        th->input_text,
                        1,
                        text_clip);
            }
            break;
        }

        case TORIRS_CHROME_W_CUSTOM:
        {
            struct ToriRSChromeRect box;
            struct ToriRSChromeRect inner;
            struct ToriRSChromeRect visible;

            if( w->label[0] )
                dbg_push_text(
                    ui,
                    row_x,
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->label,
                    w->color ? w->color : th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);

            box.x = row_x;
            box.y = row_y + (w->label[0] ? DBG_ROW_H : 0);
            box.w = w->w;
            box.h = w->view_h + 2 * DBG_RULE;
            if( box.w <= 2 * DBG_RULE || box.h <= 2 * DBG_RULE )
                break;

            /* The chrome owns the well; plugin pixels begin one rule inside
             * it and are later intersected with this exact visible clip. */
            dbg_push_rect(ui, box.x, box.y, box.w, box.h, th->textarea_bg, 1, clip);
            dbg_push_rect(ui, box.x, box.y, box.w, box.h, th->dropdown_border, 0, clip);
            dbg_push_rect(
                ui,
                box.x + DBG_RULE,
                box.y + DBG_RULE,
                box.w - 2 * DBG_RULE,
                box.h - 2 * DBG_RULE,
                ui->focus == widget ? th->input_border_focus
                                    : th->dropdown_border_inner,
                0,
                clip);

            inner.x = box.x + DBG_RULE;
            inner.y = box.y + DBG_RULE;
            inner.w = box.w - 2 * DBG_RULE;
            inner.h = box.h - 2 * DBG_RULE;
            visible = dbg_rect_clip(clip, inner);
            w->custom_clip_x = visible.x;
            w->custom_clip_y = visible.y;
            w->custom_clip_w = visible.w;
            w->custom_clip_h = visible.h;
            break;
        }

        case TORIRS_CHROME_W_COLORPICK:
        {
            /* The same labelled field a text row wears, with a swatch sitting
             * inside its box at the left. The swatch is the popup's handle and
             * the rest of the box is an ordinary text field, so the row offers
             * both ways to say a colour without either one being hidden behind
             * a mode. */
            int const label_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->label);
            int const box_x = row_x + dbg_row_box_offset(ui, w);
            int const box_y = row_y + dbg_row_box_top(ui, w);
            int const box_h = row_h - dbg_row_box_top(ui, w);
            int const box_w = row_x + w->w - box_x;
            int const focused = ui->focus == widget;
            int const open = ui->colorpick_open == widget;
            int const sw_x = box_x + DBG_PX(3);
            int const sw_y = box_y + (box_h - DBG_SWATCH) / 2;
            struct ToriRSChromeRect inner;
            int text_x;
            int caret_px;

            if( label_w > 0 )
                dbg_push_text(
                    ui,
                    row_x,
                    dbg_row_text_baseline(ui, row_y, DBG_ROW_H),
                    w->label,
                    w->color ? w->color : th->text_dim,
                    ui->theme.font_row,
                    0,
                    clip);
            if( box_w <= 0 )
                break;

            {
                struct ToriRSChromeRect field;
                field.x = box_x;
                field.y = box_y;
                field.w = box_w;
                field.h = box_h;
                dbg_push_field_chrome(ui, field, clip);
                if( focused )
                    dbg_push_field_focus(ui, field, clip);
            }

            /* The sample, framed so a colour close to the field's own black
             * still reads as a swatch rather than as a hole in the box. An
             * open picker outlines it in the accent, which is the only thing
             * on the row that says which field the popup belongs to. */
            dbg_push_rect(
                ui, sw_x, sw_y, DBG_SWATCH, DBG_SWATCH,
                ToriRSChrome_Hsl16ToRgb(w->selected), 1, clip);
            dbg_push_rect(
                ui, sw_x, sw_y, DBG_SWATCH, DBG_SWATCH,
                (open || hovered) ? th->outline_hover : th->dropdown_border_inner, 0, clip);

            inner.x = sw_x + DBG_SWATCH + DBG_SWATCH_GAP;
            inner.y = box_y + DBG_RULE;
            inner.w = box_x + box_w - DBG_INPUT_PAD_X - inner.x;
            inner.h = box_h - 2 * DBG_RULE;
            if( inner.w < 0 )
                inner.w = 0;
            text_x = inner.x;
            caret_px = dbg_measure_prefix(ui->theme.font_row, ui->scale_q, w->text, w->caret);
            if( caret_px > inner.w )
                text_x -= caret_px - inner.w;

            /* The field's inner box is where the hex may run, the panel's
             * clip is where anything may paint: a colour row straddling the
             * scroll fold had its swatch and frame cut at the fold and its
             * hex drawn whole below the panel, over the chat. */
            {
                struct ToriRSChromeRect const text_clip = dbg_rect_clip(clip, inner);
                /* All selected: the band behind the hex. */
                if( focused && ui->select_all )
                    dbg_push_selection(
                        ui,
                        text_x,
                        box_y + DBG_FIELD_INSET,
                        ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, w->text),
                        box_h - 2 * DBG_FIELD_INSET,
                        text_clip);
                dbg_push_text(
                    ui,
                    text_x,
                    dbg_row_text_baseline(ui, box_y, box_h),
                    w->text,
                    th->input_text,
                    ui->theme.font_row,
                    0,
                    text_clip);
                if( focused && ui->caret_visible )
                    dbg_push_rect(
                        ui,
                        text_x + caret_px,
                        box_y + DBG_FIELD_INSET,
                        DBG_RULE,
                        box_h - 2 * DBG_FIELD_INSET,
                        th->input_text,
                        1,
                        text_clip);
            }
            break;
        }

        default:
            (void)dbg_ext_draw(ui, w, widget, row_x, row_y, row_h, hovered, clip);
            break;
        }

        /*
         * Trim a straddling row's hit box to the part of it you can see.
         *
         * Only the scrolling case can produce one: the row is drawn clipped, so
         * without this its clickable area would extend past the fold and a
         * click on the footer strip -- or on the resize grip -- would land on
         * the half-row above or below it.
         */
        if( overflow )
        {
            int const top = w->y < content_top ? content_top : w->y;
            int const bot = w->y + w->h > content_bot ? content_bot : w->y + w->h;
            w->y = top;
            w->h = bot - top > 0 ? bot - top : 0;
        }
        row_y += row_h + DBG_ROW_GAP;
    }
}

/*
 * A menu panel: the minimenu's chrome and geometry (see dbg_menu_layout),
 * rows top-to-bottom.
 */
static void
dbg_build_menu(struct ToriRSChrome* ui, struct ToriRSChromePanel* p)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    struct DbgMenuLayout const l =
        dbg_menu_layout(ToriRSChrome_FontLineBoxQ(ui->theme.font_menu, ui->scale_q), ui->scale_q);
    struct ToriRSChromeRect clip;
    int content_w = 0;
    int rows = 0;
    int widget;
    int row;

    for( widget = p->first_widget; widget >= 0; widget = ui->widgets[widget].next )
    {
        int const w =
            ToriRSChrome_MeasureTextQ(ui->theme.font_menu, ui->scale_q, ui->widgets[widget].text);
        if( w > content_w )
            content_w = w;
        rows++;
    }
    if( p->title[0] )
    {
        int const tw = ToriRSChrome_MeasureTextQ(ui->theme.font_title, ui->scale_q, p->title);
        if( tw > content_w )
            content_w = tw;
    }

    p->w = p->fixed_w > 0 ? p->fixed_w : content_w + l.width_pad;
    p->h = rows * l.row_stride + l.chrome_h;

    clip.x = p->x;
    clip.y = p->y;
    clip.w = p->w;
    clip.h = p->h;

    /* Body, black title bar, separator, bottom rule, side rails — the same
     * six boxes emit_minimenu draws, in the same order. */
    dbg_push_rect(ui, p->x, p->y, p->w, p->h, th->menu_body, 1, clip);
    dbg_push_rect(
        ui,
        p->x + DBG_RULE,
        p->y + DBG_RULE,
        p->w - 2 * DBG_RULE,
        l.header_bar_h,
        th->menu_chrome,
        1,
        clip);
    dbg_push_rect(
        ui,
        p->x + DBG_RULE,
        p->y + l.separator_y,
        p->w - 2 * DBG_RULE,
        DBG_RULE,
        th->menu_chrome,
        1,
        clip);
    dbg_push_rect(
        ui,
        p->x + DBG_RULE,
        p->y + p->h - 2 * DBG_RULE,
        p->w - 2 * DBG_RULE,
        DBG_RULE,
        th->menu_chrome,
        1,
        clip);
    dbg_push_rect(
        ui,
        p->x + DBG_RULE,
        p->y + l.separator_y,
        DBG_RULE,
        p->h - l.border_inset,
        th->menu_chrome,
        1,
        clip);
    dbg_push_rect(
        ui,
        p->x + p->w - 2 * DBG_RULE,
        p->y + l.separator_y,
        DBG_RULE,
        p->h - l.border_inset,
        th->menu_chrome,
        1,
        clip);
    dbg_push_text(
        ui,
        p->x + DBG_PX(3),
        p->y + DBG_PX(2) + ToriRSChrome_FontLineHeightQ(ui->theme.font_title, ui->scale_q),
        p->title,
        th->menu_title_text,
        ui->theme.font_title,
        0,
        clip);

    row = 0;
    for( widget = p->first_widget; widget >= 0; widget = ui->widgets[widget].next )
    {
        struct ToriRSChromeWidget* w = &ui->widgets[widget];
        int const baseline = p->y + row * l.row_stride + l.option_base_y;
        int const hovered = ui->hover == widget;

        /* The hit box the reference minimenu uses, so a row picked here is the
         * row drawn here. */
        w->x = p->x;
        w->y = baseline - l.hover_above;
        w->w = p->w;
        w->h = l.hover_above + l.hover_below;

        /* Flat: the row under the pointer is a filled band between the rails,
         * as in every menu of a desktop editor; the minimenu says it with the
         * ink alone. */
        if( th->flat_controls && hovered )
            dbg_push_rect_trans(
                ui, p->x + 2 * DBG_RULE, w->y, p->w - 4 * DBG_RULE, w->h, th->selection_bg, 1,
                th->selection_trans, clip);
        dbg_push_text(
            ui,
            p->x + DBG_PX(3),
            baseline,
            w->text,
            hovered ? th->menu_hover_text : (w->color ? w->color : th->menu_text),
            ui->theme.font_menu,
            th->menu_text_shadowed,
            clip);
        row++;
    }
}

static void
dbg_build_dropdown_list(struct ToriRSChrome* ui);
static struct ToriRSChromeRect
dbg_dropdown_rect(struct ToriRSChrome const* ui);
static void
dbg_build_colorpick_popup(struct ToriRSChrome* ui);

/*
 * The File/Edit bar: one horizontal row of menu titles across the top.
 *
 * Chrome-wise it is the minimenu header stretched across the screen -- black
 * strip, menu-face titles, accent on hover -- and each title is a menu-mode
 * dropdown whose option list opens beneath it, reusing the popup machinery
 * wholesale rather than growing a second popup implementation.
 */
/** How see-through the rule before a caption is (0 opaque, 255 invisible):
 *  the dim ink thinned until it is a division, not a line of text. */
#define DBG_MENUBAR_RULE_TRANS 150

/** Is this run of a MENUBAR strip drawn as a group's caption? Only a LABEL
 *  the host marked, and only under a flat theme
 *  (ToriRSChrome_LabelSetCaption). */
static int
dbg_menubar_caption(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    return ui->theme.flat_controls && w->kind == TORIRS_CHROME_W_LABEL && w->caption;
}

/** The face a run of a MENUBAR strip is measured and drawn in: the small one
 *  for a caption, the menu face for everything else. */
static int
dbg_menubar_font(struct ToriRSChrome const* ui, struct ToriRSChromeWidget const* w)
{
    return dbg_menubar_caption(ui, w) ? ui->theme.font_small : ui->theme.font_menu;
}

static void
dbg_build_menubar(struct ToriRSChrome* ui, struct ToriRSChromePanel* p)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    int const line = ToriRSChrome_FontLineBoxQ(ui->theme.font_menu, ui->scale_q);
    struct ToriRSChromeRect clip;
    int pen_x;
    int widget;
    int content_w = 0;
    int first = 1;

    p->h = line + DBG_PX(4);
    for( widget = p->first_widget; widget >= 0; widget = ui->widgets[widget].next )
    {
        struct ToriRSChromeWidget const* w = &ui->widgets[widget];
        if( w->hidden )
            continue;
        content_w +=
            ToriRSChrome_MeasureTextQ(dbg_menubar_font(ui, w), ui->scale_q, w->text) +
            2 * DBG_PAD_X;
    }
    p->w = p->fixed_w > 0 ? p->fixed_w : content_w + 2 * DBG_RULE;

    clip.x = p->x;
    clip.y = p->y;
    clip.w = p->w;
    clip.h = p->h;
    dbg_push_rect(ui, p->x, p->y, p->w, p->h, th->menu_chrome, 1, clip);
    /* The border. In the body colour, not panel_border: the bar's fill is the
     * chrome black, and in the osrs theme panel_border is black too -- a
     * black-on-black outline is the "missing border" this line exists to fix.
     * The body brown is the one colour the minimenu already pairs with its
     * black header, so the bar reads as the same chrome family. A flat bar
     * has none: it is a band of its own colour from edge to edge. */
    if( !th->flat_controls )
        dbg_push_rect(ui, p->x, p->y, p->w, p->h, th->menu_body, 0, clip);

    pen_x = p->x + DBG_PAD_X;
    for( widget = p->first_widget; widget >= 0; widget = ui->widgets[widget].next )
    {
        struct ToriRSChromeWidget* w = &ui->widgets[widget];
        int const font = dbg_menubar_font(ui, w);
        int tw;
        int const hovered = ui->hover == widget || ui->dropdown_open == widget;
        int const toggled = w->checked && w->kind == TORIRS_CHROME_W_MENUITEM;

        if( w->hidden )
        {
            w->x = 0;
            w->y = 0;
            w->w = 0;
            w->h = 0;
            continue;
        }
        tw = ToriRSChrome_MeasureTextQ(font, ui->scale_q, w->text);
        w->x = pen_x - DBG_PAD_X / 2;
        w->y = p->y;
        w->w = tw + DBG_PAD_X;
        w->h = p->h;
        if( dbg_menubar_caption(ui, w) )
        {
            /* A caption: the rule that ends the group before it, standing in
             * the room the caption's leading spaces hold open, then the word
             * in the small face and the dim ink, centred on the bar. The run
             * still advances by its whole measured width, spaces included, so
             * the bar is as wide as it measured. */
            int lead = 0;
            int lead_w;
            while( w->text[lead] == ' ' )
                lead++;
            lead_w = lead * ToriRSChrome_GlyphAdvanceQ(font, ui->scale_q, ' ');
            if( !first )
                dbg_push_rect_trans(
                    ui, pen_x - DBG_PAD_X + lead_w / 2, p->y + DBG_PX(5), DBG_RULE,
                    p->h - 2 * DBG_PX(5), th->text_dim, 1, DBG_MENUBAR_RULE_TRANS, clip);
            dbg_push_text(
                ui,
                pen_x + lead_w,
                p->y + (p->h - ToriRSChrome_FontLineBoxQ(font, ui->scale_q)) / 2 +
                    ToriRSChrome_FontLineHeightQ(font, ui->scale_q),
                w->text + lead,
                w->color ? w->color : th->text_dim,
                font,
                th->menu_text_shadowed,
                clip);
        }
        else if( th->flat_controls )
        {
            /* Flat: a toggle that is on (the editor's Level and Workspace
             * rows) is a filled pill in the checked-button colour under the
             * selection ink; an item under the pointer, or the menu that is
             * open, a lighter band. Nothing is outlined, and a label that is
             * not an item (a status run) answers to the pointer with
             * nothing. */
            int const item =
                w->kind == TORIRS_CHROME_W_MENUITEM || w->kind == TORIRS_CHROME_W_DROPDOWN;
            if( toggled )
                dbg_push_rect(
                    ui, w->x, w->y + DBG_PX(3), w->w, w->h - 2 * DBG_PX(3), th->button_bg_checked,
                    1, clip);
            else if( item && hovered && !w->disabled )
                dbg_push_rect(
                    ui, w->x, w->y + DBG_PX(3), w->w, w->h - 2 * DBG_PX(3), th->button_bg_hover,
                    1, clip);
            dbg_push_text(
                ui,
                pen_x,
                p->y + DBG_PX(2) + ToriRSChrome_FontLineHeightQ(font, ui->scale_q),
                w->text,
                w->disabled               ? th->text_dim
                : toggled                 ? th->selection_text
                : item && hovered         ? th->text_hover
                : w->color                ? w->color
                : item                    ? th->panel_title_text
                                          : th->text,
                font,
                th->menu_text_shadowed,
                clip);
        }
        else
        {
            /* A bar item can be a toggle (the map editor's Level row): checked
             * is a pressed box -- the body brown under accent ink, ruled in
             * accent -- and disabled is the dim ink, never accent on hover. */
            if( toggled )
            {
                dbg_push_rect(
                    ui, w->x, w->y + DBG_PX(1), w->w, w->h - DBG_PX(2), th->menu_body, 1, clip);
                dbg_push_rect(
                    ui, w->x, w->y + DBG_PX(1), w->w, w->h - DBG_PX(2), th->accent, 0, clip);
            }
            dbg_push_text(
                ui,
                pen_x,
                p->y + DBG_PX(2) + ToriRSChrome_FontLineHeightQ(font, ui->scale_q),
                w->text,
                w->disabled          ? th->text_dim
                : hovered || toggled ? th->accent
                                     : th->panel_title_text,
                font,
                th->menu_text_shadowed,
                clip);
        }
        first = 0;
        pen_x += tw + 2 * DBG_PAD_X;
    }
}

int
ToriRSChrome_Build(struct ToriRSChrome* ui)
{
    int z_order[TORIRS_CHROME_MAX_PANELS];
    int z_count;
    int veiled = 0;

    assert(ui);
    /* The retained-mode payoff: a frame in which nothing moved does no
     * measurement, no layout and no display-list work at all. */
    if( !ui->dirty )
        return 0;

    ui->prim_count = 0;
    ui->overlay_prim_start = 0;
    ui->overflow = 0;
    /* With the prims, not after them: every string in the pool is pointed at by
     * a prim of the list being thrown away, and a pool that outlived one build
     * would hand the next one's lines to prims still holding the last one's. */
    ui->wrap_used = 0;
    /* Bumped here rather than at the end, so it moves even on a build that
     * ends up emitting nothing -- a panel being hidden is a change a host
     * copying this list has to see. */
    ui->build_serial++;

    /* Docked panels first take their place from the surface: the rest of the
     * build lays each one out at the box this gives it. */
    dbg_dock_layout(ui);
    /* Then every attached panel under its parent, as the parent will be
     * built: the two land in this one display list. */
    dbg_attach_layout(ui);

    /*
     * The panels, bottom to top, in the one stacking order the hit tests walk
     * back down (dbg_z_order): each layer's panels with its maximised one
     * over them, then -- over a veil across the whole surface -- the modal
     * ones, so a dialog is never buried under a panel that happens to sit
     * later in the array.
     */
    z_count = dbg_z_order(ui, z_order);
    for( int z = 0; z < z_count; z++ )
    {
        int const i = z_order[z];
        struct ToriRSChromePanel* p = &ui->panels[i];
        struct ToriRSChromeRect rect;
        int prim_mark;
        int wrap_mark;

        /* The veil, once, under the first dialog that is up: every panel
         * that is not a dialog has been drawn by now. */
        if( p->visible && p->modal && !veiled )
        {
            struct ToriRSChromeRect veil;
            veiled = 1;
            veil.x = 0;
            veil.y = 0;
            veil.w = ui->surface_w > 0 ? ui->surface_w : 4096;
            veil.h = ui->surface_h > 0 ? ui->surface_h : 4096;
            dbg_push_rect_trans(
                ui, veil.x, veil.y, veil.w, veil.h, ui->theme.dropdown_veil, 1, 128, veil);
        }
        prim_mark = ui->prim_count;
        wrap_mark = ui->wrap_used;

        if( !p->visible )
        {
            if( p->dirty )
            {
                dbg_damage_add(ui, p->last_rect);
                p->last_rect.w = 0;
                p->last_rect.h = 0;
                p->dirty = 0;
                p->paint_only_dirty = 0;
            }
            continue;
        }

        if( p->style == TORIRS_CHROME_PANEL_MENU )
            dbg_build_menu(ui, p);
        else if( p->style == TORIRS_CHROME_PANEL_MENUBAR )
            dbg_build_menubar(ui, p);
        else if( p->style == TORIRS_CHROME_PANEL_TOOLBAR )
            dbg_build_toolbar(ui, p);
        else
        {
            dbg_build_window(ui, p);
            /*
             * A centred dialog's size is only known once it is built, so a
             * size that moved its centre is built once more at the new place
             * -- rolling the display list back rather than shifting every prim,
             * which would also have to move each row's hit box.
             */
            if( p->modal && p->modal_centred && ui->surface_w > 0 && ui->surface_h > 0 )
            {
                int cx = (ui->surface_w - p->w) / 2;
                int cy = (ui->surface_h - p->h) / 2;
                cx = cx < 0 ? 0 : cx;
                cy = cy < 0 ? 0 : cy;
                if( cx != p->x || cy != p->y )
                {
                    ui->prim_count = prim_mark;
                    ui->wrap_used = wrap_mark;
                    p->x = cx;
                    p->y = cy;
                    dbg_build_window(ui, p);
                }
            }
            if( p->dock != TORIRS_CHROME_DOCK_NONE && p->dock != TORIRS_CHROME_DOCK_FILL )
                dbg_push_splitter(ui, p);
        }

        rect.x = p->x;
        rect.y = p->y;
        rect.w = p->w;
        rect.h = p->h;
        /* Layout is itself a retained property producer. Recording the
         * resolved RECT here guarantees that a caller which drained value
         * changes before Build still publishes the later geometry change,
         * without making the executor rediscover it by scanning panels. */
        if( rect.x != p->last_rect.x || rect.y != p->last_rect.y ||
            rect.w != p->last_rect.w || rect.h != p->last_rect.h )
            dbg_change_panel(ui, i, TORIRS_CHROME_CHANGE_PANEL_RECT);
        if( p->dirty )
        {
            if( !p->paint_only_dirty )
            {
                /* Old bounds ∪ new bounds: a panel that shrank or moved leaves
                 * the vacated pixels invalid too. Paint-only rows accumulated
                 * their exact damage at mutation time and skip this broad union. */
                dbg_damage_add(ui, p->last_rect);
                dbg_damage_add(ui, rect);
            }
            p->dirty = 0;
            p->paint_only_dirty = 0;
        }
        p->last_rect = rect;
    }

    /* After every panel, so the open list is never buried under one drawn
     * later. This is the whole reason the list is overlay state rather than a
     * child of the panel that owns the dropdown. */
    ui->overlay_prim_start = ui->prim_count;
    dbg_build_dropdown_list(ui);
    dbg_build_colorpick_popup(ui);
    dbg_build_tooltip(ui);

    ui->dirty = 0;
    return 1;
}

/** Screen rect of the open list, or a zero rect when none is open. */
static struct ToriRSChromeRect
dbg_dropdown_rect(struct ToriRSChrome const* ui)
{
    struct ToriRSChromeRect rect = { 0, 0, 0, 0 };
    struct ToriRSChromeWidget const* w;
    int rows;

    if( ui->dropdown_open < 0 )
        return rect;

    w = &ui->widgets[ui->dropdown_open];
    rows = dbg_dropdown_rows_of(ui, w);
    if( rows <= 0 )
        return rect;

    if( w->menu_mode )
    {
        /* A menu list is sized to its rows, not to the title above it. */
        int widest = 0;
        for( int i = 0; i < w->option_count; i++ )
        {
            int const ow = dbg_measure_tabbed(
                ui->theme.font_row, ui->scale_q, dbg_option_label(ui, w, i), DBG_PX(16));
            if( ow > widest )
                widest = ow;
        }
        rect.x = w->x;
        rect.w = widest + 2 * DBG_INPUT_PAD_X + DBG_PX(6);
    }
    else
    {
        rect.x = w->x + dbg_row_box_offset(ui, w);
        rect.w = w->x + w->w - rect.x;
    }
    rect.y = w->y + w->h;
    /* Rows plus a pad above and below, which is script_9114's `$int26 + 4`. */
    rect.h = rows * DBG_DROP_ROW_H + 2 * DBG_DROP_LIST_PAD;
    /* Inside the surface sideways: a menu list wider than what is right of
     * its title (the View menu on a narrow window) is pulled back to the
     * right edge rather than cut off there, and never past the left one. */
    if( ui->surface_w > 0 && rect.x + rect.w > ui->surface_w )
        rect.x = ui->surface_w - rect.w;
    if( rect.x < 0 )
        rect.x = 0;

    /*
     * BELOW the box, unless below the box is off the surface.
     *
     * The reference drops its lists downward and so does this, because a list
     * that opens upward when it did not have to reads as the row jumping. But
     * downward-or-nothing is how the last row of a full-height window got a
     * list with one entry against the bottom edge and eight more past it: not
     * clipped tidily, half a glyph, and no way to reach the options at all.
     *
     * The box's own TOP is what it flips above -- the caption of a stacked row
     * sits above that and is not part of the control. When neither side has
     * room the list takes the bigger one and is pulled inside the surface,
     * which is the only remaining answer that leaves rows on screen.
     */
    if( ui->surface_h > 0 && rect.y + rect.h > ui->surface_h )
    {
        int const box_top = w->y + dbg_row_box_top(ui, w);
        int const below = ui->surface_h - rect.y;
        int const above = box_top;

        if( rect.h <= above )
            rect.y = box_top - rect.h;
        else if( above > below )
            rect.y = 0;
        else
            rect.y = ui->surface_h - rect.h;
        if( rect.y < 0 )
            rect.y = 0;
    }
    return rect;
}

/** Rows the open list shows at once. */
static int
dbg_dropdown_rows(struct ToriRSChrome const* ui)
{
    struct ToriRSChromeWidget const* w;

    assert(ui->dropdown_open >= 0);
    w = &ui->widgets[ui->dropdown_open];
    return dbg_dropdown_rows_of(ui, w);
}

/**
 * The open list's scrollbar column, or a zero rect when the list does not
 * scroll.
 *
 * Inside the list rather than beside it, which is where the cache puts it --
 * interface 134's floating list is 100 wide and holds an 80-wide row column
 * next to a 16-wide bar. So the rows lose the width the bar takes, and a long
 * option is clipped at the bar instead of running under it.
 */
static struct ToriRSChromeRect
dbg_dropdown_scrollbar_rect(struct ToriRSChrome const* ui)
{
    struct ToriRSChromeRect bar = { 0, 0, 0, 0 };
    struct ToriRSChromeRect rect;
    struct ToriRSChromeWidget const* w;

    if( ui->dropdown_open < 0 )
        return bar;
    w = &ui->widgets[ui->dropdown_open];
    if( w->option_count <= dbg_dropdown_rows(ui) )
        return bar;

    rect = dbg_dropdown_rect(ui);
    if( rect.w <= 2 * DBG_DROP_LIST_PAD + DBG_SCROLL_W )
        return bar;
    bar.x = rect.x + rect.w - DBG_DROP_LIST_PAD - DBG_SCROLL_W;
    bar.y = rect.y + DBG_DROP_LIST_PAD;
    bar.w = DBG_SCROLL_W;
    bar.h = rect.h - 2 * DBG_DROP_LIST_PAD;
    return bar;
}

/** The open list's scroll position, its window and its content, in pixels --
 *  the units dbg_scroll_geom works in. */
static void
dbg_dropdown_scroll_px(struct ToriRSChrome const* ui, int* content, int* view, int* offset)
{
    struct ToriRSChromeWidget const* w = &ui->widgets[ui->dropdown_open];

    assert(content);
    assert(view);
    assert(offset);
    *content = w->option_count * DBG_DROP_ROW_H;
    *view = dbg_dropdown_rows(ui) * DBG_DROP_ROW_H;
    *offset = w->scroll * DBG_DROP_ROW_H;
}

static void
dbg_build_dropdown_list(struct ToriRSChrome* ui)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    struct ToriRSChromeWidget const* w;
    struct ToriRSChromeRect rect;
    struct ToriRSChromeRect clip;
    struct ToriRSChromeRect row_clip;
    struct ToriRSChromeRect bar;
    int rows;
    int row_x;
    int row_w;

    if( ui->dropdown_open < 0 )
        return;

    w = &ui->widgets[ui->dropdown_open];
    rect = dbg_dropdown_rect(ui);
    if( rect.w <= 0 || rect.h <= 0 )
        return;

    rows = dbg_dropdown_rows(ui);
    clip = rect;
    bar = dbg_dropdown_scrollbar_rect(ui);
    row_x = rect.x + DBG_DROP_LIST_PAD;
    row_w = rect.w - 2 * DBG_DROP_LIST_PAD - (bar.w > 0 ? bar.w : 0);
    row_clip = clip;
    if( row_clip.w > row_x + row_w - row_clip.x )
        row_clip.w = row_x + row_w - row_clip.x;
    if( row_clip.w < 0 )
        row_clip.w = 0;

    /*
     * The body, in whichever of the two the list is.
     *
     * A value list is the cache's dropdown: graphic_1040 tiled, a *lighter*
     * parchment than the graphic_297 a panel and a closed button wear. A menu
     * list is the minimenu, and keeps the minimenu's flat brown -- the two are
     * different widgets in the game and the split is here rather than in the
     * theme because no palette can turn one into the other.
     *
     * Flat fill first either way: the tile has transparent pixels at its edges.
     */
    dbg_push_rect(ui, rect.x, rect.y, rect.w, rect.h, th->menu_body, 1, clip);
    if( !w->menu_mode && th->skin_dropdown && dbg_skin_has(ui, TORIRS_CHROME_SKIN_DROPDOWN_BODY) )
        dbg_fill_tiled(
            ui, rect.x, rect.y, rect.w, rect.h, TORIRS_CHROME_SKIN_DROPDOWN_BODY, ui->skin_tile_w,
            ui->skin_tile_h, clip);
    /*
     * The edge, and it is NOT the same edge for the two widgets.
     *
     * A value list wears the box its own button wears -- script_3850's
     * near-black frame with the grey inset a pixel inside it -- because in the
     * reference the two are one control seen open: the button's frame runs
     * down into the list's, and a list edged in a single flat rule reads as a
     * tooltip that happened to appear under a field. A menu keeps the
     * minimenu's one-pixel chrome, which is the whole of the border that
     * widget has.
     */
    if( w->menu_mode )
        dbg_push_rect(ui, rect.x, rect.y, rect.w, rect.h, th->menu_chrome, 0, clip);
    else
    {
        dbg_push_rect(ui, rect.x, rect.y, rect.w, rect.h, th->dropdown_border, 0, clip);
        dbg_push_rect(
            ui, rect.x + DBG_RULE, rect.y + DBG_RULE, rect.w - 2 * DBG_RULE,
            rect.h - 2 * DBG_RULE, th->dropdown_border_inner, 0, clip);
    }

    for( int row = 0; row < rows; row++ )
    {
        int const index = w->scroll + row;
        int const y = rect.y + DBG_DROP_LIST_PAD + row * DBG_DROP_ROW_H;
        int const enabled = dbg_option_enabled(ui, w, index);
        int const hovered = enabled && ui->dropdown_hover_row == row;
        int const baseline =
            y + (DBG_DROP_ROW_H - ToriRSChrome_FontLineBoxQ(th->font_row, ui->scale_q)) / 2 +
            ToriRSChrome_FontLineHeightQ(th->font_row, ui->scale_q);
        int text_x = row_x + DBG_INPUT_PAD_X;

        if( index < 0 || index >= w->option_count )
            break;

        if( w->menu_mode )
        {
            /* The minimenu's row: left-aligned, and the cursor picks it out by
             * turning the text yellow rather than by lighting the row. A
             * chord after a tab sits at the row's right edge. */
            char left[TORIRS_CHROME_INPUT_MAX];
            char const* label = dbg_option_label(ui, w, index);
            char const* right = dbg_tab_split(label, left, (int)sizeof(left));
            uint32_t const ink = hovered ? th->menu_hover_text : th->menu_text;

            /* Flat: the row under the pointer is a filled band across the
             * row column, under the hover ink. */
            if( th->flat_controls && hovered )
                dbg_push_rect_trans(
                    ui, row_x, y, row_w, DBG_DROP_ROW_H, th->selection_bg, 1, th->selection_trans,
                    clip);
            /* A TEXT prim borrows its string: the left part is copied into
             * the build's scratch, the right part is the label's own tail. */
            dbg_push_text(
                ui, text_x, baseline, right ? dbg_wrap_line(ui, label, (int)(right - 1 - label)) : label, ink,
                th->font_row, 0, row_clip);
            if( right )
                dbg_push_text(
                    ui,
                    row_x + row_w - DBG_INPUT_PAD_X - ToriRSChrome_MeasureTextQ(th->font_row, ui->scale_q, right),
                    baseline,
                    right,
                    /* Flat: the chord (or the state) is the quiet half of the
                     * row, except on the band, where the dim ink is too close
                     * to the fill. */
                    th->flat_controls && !hovered ? th->text_dim : ink,
                    th->font_row,
                    0,
                    row_clip);
            continue;
        }

        {
            /*
             * The bands alternate on the OPTION index, not on the screen row,
             * so scrolling slides the stripes with the text instead of leaving
             * them pinned to the window and strobing under it.
             */
            int trans = (index & 1) ? th->dropdown_band_trans_alt : th->dropdown_band_trans;
            int const shown_w =
                ToriRSChrome_MeasureTextQ(
                    th->font_row, ui->scale_q, dbg_option_label(ui, w, index));

            if( hovered )
                trans = th->dropdown_row_trans_hover;
            /* Flat: no bands, a filled one under the pointer, and the option
             * read from the left like the value in the closed field. */
            if( th->flat_controls && hovered )
                dbg_push_rect_trans(
                    ui, row_x, y, row_w, DBG_DROP_ROW_H, th->selection_bg, 1, th->selection_trans,
                    clip);
            else if( !th->flat_controls )
                dbg_push_rect_trans(
                    ui, row_x, y, row_w, DBG_DROP_ROW_H, th->dropdown_veil, 1, trans, clip);

            /* Centred, as `cc_settextalign(1, 1, 14)` centres every row of the
             * reference's list -- and left-aligned instead when the option is
             * too wide for the column, where centring would clip both ends. */
            if( shown_w < row_w - 2 * DBG_INPUT_PAD_X && !th->flat_controls )
                text_x = row_x + (row_w - shown_w) / 2;
            /*
             * Every row in the SAME orange, the chosen one included.
             *
             * It used to go accent-yellow, which is a marker the reference's
             * list does not carry: the row the pointer is on is the only one
             * picked out there, and it is picked out by its BAND. A second
             * highlight in a second colour reads as two cursors, and the
             * chosen option is already stated by the button above the list.
             */
            dbg_push_text(
                ui,
                text_x,
                baseline,
                dbg_option_label(ui, w, index),
                !enabled                           ? th->text_dim
                : th->flat_controls && hovered ? th->selection_text
                                               : th->dropdown_text,
                th->font_row,
                0,
                row_clip);
        }
    }

    /* The bar the game draws beside every list that overflows. A long palette
     * with no bar gives no clue how far down it goes -- and no way to get
     * there but the wheel. */
    if( bar.w > 0 )
    {
        int content;
        int view;
        int offset;
        dbg_dropdown_scroll_px(ui, &content, &view, &offset);
        dbg_push_scrollbar(ui, bar, content, view, offset, clip);
    }
}

/* ---- the colour picker's popup -------------------------------------------
 *
 * Three bars, one per HSL16 axis, drawn as a run of cells sampled along the
 * axis they name. Bars rather than a hue/lightness square with a saturation
 * slider beside it -- the shape most RGB pickers use -- because the axes here
 * are not continuous: hue has 64 values and saturation has EIGHT, and a square
 * would render those eight as a smooth gradient the pointer cannot actually
 * land between. One bar per axis shows the resolution honestly, and a sweep
 * along it lands on cells the renderer can produce.
 *
 * Drawn after every panel for the same reason the dropdown list is: a popup
 * that is a child of its panel is a popup its neighbours can be drawn over.
 */

/** How many values each bar spans, by enum ToriRSChromeColorBar. */
static int
dbg_colorbar_steps(int bar)
{
    switch( bar )
    {
    case TORIRS_CHROME_COLORBAR_HUE:
        return TORIRS_CHROME_COLOR_HUE_STEPS;
    case TORIRS_CHROME_COLORBAR_SAT:
        return TORIRS_CHROME_COLOR_SAT_STEPS;
    case TORIRS_CHROME_COLORBAR_LUM:
        return TORIRS_CHROME_COLOR_LUM_STEPS;
    default:
        return 0;
    }
}

/** The value on `bar` of a packed HSL16. */
static int
dbg_colorbar_value(int hsl16, int bar)
{
    int hue;
    int sat;
    int lum;
    ToriRSChrome_Hsl16Split(hsl16, &hue, &sat, &lum);
    switch( bar )
    {
    case TORIRS_CHROME_COLORBAR_HUE:
        return hue;
    case TORIRS_CHROME_COLORBAR_SAT:
        return sat;
    case TORIRS_CHROME_COLORBAR_LUM:
        return lum;
    default:
        return 0;
    }
}

/** `hsl16` with `bar`'s axis moved to `value`, the other two left alone. */
static int
dbg_colorbar_with(int hsl16, int bar, int value)
{
    int hue;
    int sat;
    int lum;
    ToriRSChrome_Hsl16Split(hsl16, &hue, &sat, &lum);
    switch( bar )
    {
    case TORIRS_CHROME_COLORBAR_HUE:
        hue = value;
        break;
    case TORIRS_CHROME_COLORBAR_SAT:
        sat = value;
        break;
    case TORIRS_CHROME_COLORBAR_LUM:
        lum = value;
        break;
    default:
        return hsl16;
    }
    return ToriRSChrome_Hsl16Pack(hue, sat, lum);
}

/** The caption in front of one bar. One character so the column it costs is a
 *  column, not a margin. */
static char const*
dbg_colorbar_caption(int bar)
{
    switch( bar )
    {
    case TORIRS_CHROME_COLORBAR_HUE:
        return "H";
    case TORIRS_CHROME_COLORBAR_SAT:
        return "S";
    case TORIRS_CHROME_COLORBAR_LUM:
        return "L";
    default:
        return "";
    }
}

/** Screen rect of the open picker's popup, or a zero rect when none is open. */
static struct ToriRSChromeRect
dbg_colorpick_rect(struct ToriRSChrome const* ui)
{
    struct ToriRSChromeRect rect = { 0, 0, 0, 0 };
    struct ToriRSChromeWidget const* w;

    if( ui->colorpick_open < 0 )
        return rect;
    w = &ui->widgets[ui->colorpick_open];
    /* Aligned with the FIELD, not with the row: the popup belongs to the box
     * the swatch is in, and hanging it off the label column would leave it
     * floating under text that has nothing to do with it. */
    rect.x = w->x + dbg_row_box_offset(ui, w);
    rect.y = w->y + w->h;
    rect.w = DBG_COLORPOP_W;
    rect.h = 2 * DBG_COLORPOP_PAD + TORIRS_CHROME_COLORBAR_COUNT * DBG_COLORBAR_H +
             (TORIRS_CHROME_COLORBAR_COUNT - 1) * DBG_COLORBAR_GAP;
    /*
     * Pulled back inside the panel when it would hang off the right edge.
     *
     * The popup is wider than the field it belongs to -- deliberately, since
     * the lightness bar's 128 steps want the pixels -- and a floating box that
     * spills past the window it came out of reads as a rendering fault rather
     * than as a popup. Shifted rather than narrowed so the bars keep their
     * resolution, and never left of the panel, so a panel narrower than the
     * popup gets one that starts flush instead of hanging off the other side.
     */
    {
        struct ToriRSChromeRect const box = ui->panels[w->panel].last_rect;
        if( box.w > 0 && rect.x + rect.w > box.x + box.w - DBG_RULE )
            rect.x = box.x + box.w - DBG_RULE - rect.w;
        if( box.w > 0 && rect.x < box.x )
            rect.x = box.x;
    }
    return rect;
}

/** Screen rect of one bar's CELLS -- the caption column is outside it, so a
 *  click on the letter is not a click on the axis. */
static struct ToriRSChromeRect
dbg_colorpick_bar_rect(struct ToriRSChrome const* ui, int bar)
{
    struct ToriRSChromeRect rect = dbg_colorpick_rect(ui);
    struct ToriRSChromeRect out = { 0, 0, 0, 0 };
    int const cap_w = ToriRSChrome_MeasureTextQ(ui->theme.font_row, ui->scale_q, "M") + DBG_PX(3);

    if( rect.w <= 0 || bar < 0 || bar >= TORIRS_CHROME_COLORBAR_COUNT )
        return out;
    out.x = rect.x + DBG_COLORPOP_PAD + cap_w;
    out.y = rect.y + DBG_COLORPOP_PAD + bar * (DBG_COLORBAR_H + DBG_COLORBAR_GAP);
    out.w = rect.x + rect.w - DBG_COLORPOP_PAD - out.x;
    out.h = DBG_COLORBAR_H;
    if( out.w < 0 )
        out.w = 0;
    return out;
}

/** Which bar (x, y) is on, or TORIRS_CHROME_COLORBAR_NONE. */
static int
dbg_colorpick_bar_at(struct ToriRSChrome const* ui, int x, int y)
{
    if( ui->colorpick_open < 0 )
        return TORIRS_CHROME_COLORBAR_NONE;
    for( int bar = 0; bar < TORIRS_CHROME_COLORBAR_COUNT; bar++ )
        if( dbg_point_in_rect(x, y, dbg_colorpick_bar_rect(ui, bar)) )
            return bar;
    return TORIRS_CHROME_COLORBAR_NONE;
}

/**
 * The value a pointer at `x` names on `bar`.
 *
 * Clamped rather than rejected, because this is also what a DRAG reads: once a
 * sweep has started on a bar it keeps that bar until the button comes up, and
 * a pointer that has run off the end should sit at the end rather than stop
 * reporting. That is what makes the two extremes reachable at all -- the last
 * cell of a bar is one cell wide and the first is against the frame.
 */
static int
dbg_colorpick_value_at(struct ToriRSChrome const* ui, int bar, int x)
{
    struct ToriRSChromeRect const rect = dbg_colorpick_bar_rect(ui, bar);
    int const steps = dbg_colorbar_steps(bar);
    int value;

    if( rect.w <= 0 || steps <= 0 )
        return 0;
    value = (x - rect.x) * steps / rect.w;
    if( value < 0 )
        value = 0;
    if( value > steps - 1 )
        value = steps - 1;
    return value;
}

/** Apply a press or a drag at `x` on `bar` to the open picker.
 *  @return 1 when the value moved. */
static int
dbg_colorpick_apply_at(struct ToriRSChrome* ui, int bar, int x)
{
    struct ToriRSChromeWidget* w;
    int next;

    if( ui->colorpick_open < 0 || bar == TORIRS_CHROME_COLORBAR_NONE )
        return 0;
    w = &ui->widgets[ui->colorpick_open];
    next = dbg_colorbar_with(w->selected, bar, dbg_colorpick_value_at(ui, bar, x));
    if( next == w->selected )
        return 0;
    w->selected = next;
    dbg_colorpick_write_text(w);
    dbg_change_widget(
        ui,
        ui->colorpick_open,
        TORIRS_CHROME_CHANGE_WIDGET_TEXT |
            TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
    dbg_dirty_widget(ui, ui->colorpick_open);
    /* The popup floats outside its panel's box, so the panel's own damage rect
     * does not cover it -- without this the bars keep the marker they had when
     * a host presents only the damaged region. */
    dbg_damage_add(ui, dbg_colorpick_rect(ui));
    return 1;
}

static void
dbg_build_colorpick_popup(struct ToriRSChrome* ui)
{
    struct ToriRSChromeTheme const* th = &ui->theme;
    struct ToriRSChromeWidget const* w;
    struct ToriRSChromeRect rect;
    struct ToriRSChromeRect clip;

    if( ui->colorpick_open < 0 )
        return;
    w = &ui->widgets[ui->colorpick_open];
    rect = dbg_colorpick_rect(ui);
    if( rect.w <= 0 || rect.h <= 0 )
        return;
    clip = rect;

    dbg_push_field_chrome(ui, rect, clip);

    for( int bar = 0; bar < TORIRS_CHROME_COLORBAR_COUNT; bar++ )
    {
        struct ToriRSChromeRect const box = dbg_colorpick_bar_rect(ui, bar);
        int const steps = dbg_colorbar_steps(bar);
        int const chosen = dbg_colorbar_value(w->selected, bar);
        /* One cell per value where the bar is wide enough, and one cell per
         * PIXEL where it is not -- a 128-step lightness ramp in an 80-pixel bar
         * would otherwise be 128 zero-width rects, which is 128 wasted prims
         * and nothing on screen. The hit test reads the full range either way,
         * so a narrow bar still reaches every value; only the picture is
         * coarser. */
        int const cells = box.w > 0 && steps > box.w ? box.w : steps;
        int mark_x = box.x;
        int mark_w = DBG_COLORBAR_MARK;

        if( box.w <= 0 || cells <= 0 )
            continue;

        dbg_push_text(
            ui,
            rect.x + DBG_COLORPOP_PAD,
            box.y + (box.h - ToriRSChrome_FontLineBoxQ(th->font_row, ui->scale_q)) / 2 +
                ToriRSChrome_FontLineHeightQ(th->font_row, ui->scale_q),
            dbg_colorbar_caption(bar),
            th->text_dim,
            th->font_row,
            0,
            clip);

        for( int i = 0; i < cells; i++ )
        {
            int const x0 = box.x + box.w * i / cells;
            int const x1 = box.x + box.w * (i + 1) / cells;
            int const value = steps * i / cells;
            if( x1 <= x0 )
                continue;
            dbg_push_rect(
                ui, x0, box.y, x1 - x0, box.h,
                ToriRSChrome_Hsl16ToRgb(dbg_colorbar_with(w->selected, bar, value)), 1, clip);
        }

        /* The marker sits over the CELL the value occupies, sized to it where
         * the cells are wide (saturation's eight are nearly twenty pixels
         * each) and to a hairline where they are not. A fixed-width marker
         * would sit inside one of the eight and read as "somewhere around
         * here" on the one axis whose steps are individually visible. */
        {
            int const cell = chosen * cells / (steps > 0 ? steps : 1);
            int const x0 = box.x + box.w * cell / cells;
            int const x1 = box.x + box.w * (cell + 1) / cells;
            if( x1 - x0 > mark_w )
                mark_w = x1 - x0;
            mark_x = x0;
            if( mark_x + mark_w > box.x + box.w )
                mark_x = box.x + box.w - mark_w;
        }
        dbg_push_rect(ui, mark_x, box.y, mark_w, box.h, th->accent, 0, clip);
        dbg_push_rect(
            ui, mark_x + DBG_RULE, box.y + DBG_RULE, mark_w - 2 * DBG_RULE,
            box.h - 2 * DBG_RULE, th->dropdown_border, 0, clip);
    }
}

struct ToriRSChromePrim const*
ToriRSChrome_Prims(struct ToriRSChrome const* ui, int* out_count)
{
    if( out_count )
        *out_count = ui ? ui->prim_count : 0;
    return ui ? ui->prims : NULL;
}

int
ToriRSChrome_OverlayPrimStart(struct ToriRSChrome const* ui)
{
    assert(ui);
    assert(ui->overlay_prim_start >= 0);
    assert(ui->overlay_prim_start <= ui->prim_count);
    return ui->overlay_prim_start;
}

int
ToriRSChrome_Damage(struct ToriRSChrome const* ui, struct ToriRSChromeRect* out)
{
    assert(ui);
    if( ui->damage.w <= 0 || ui->damage.h <= 0 )
        return 0;
    if( out )
        *out = ui->damage;
    return 1;
}

void
ToriRSChrome_DamageClear(struct ToriRSChrome* ui)
{
    assert(ui);
    ui->damage.x = 0;
    ui->damage.y = 0;
    ui->damage.w = 0;
    ui->damage.h = 0;
}

/* ---- input --------------------------------------------------------------- */

static int
dbg_point_in(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/**
 * Whether `p`, as last built, COVERS surface point (x, y): the point is in
 * its box and the panel paints there. A hollow panel's body is the host's
 * -- the point falls through to whatever is under it -- but its grip is
 * still its own.
 */
static int
dbg_panel_covers(struct ToriRSChrome const* ui, struct ToriRSChromePanel const* p, int x, int y)
{
    if( !p->visible || p->last_rect.w <= 0 )
        return 0;
    if( !dbg_point_in(x, y, p->last_rect.x, p->last_rect.y, p->last_rect.w, p->last_rect.h) )
        return 0;
    if( p->hollow )
    {
        struct ToriRSChromeRect const body = dbg_panel_body_of(
            ui, p, p->last_rect.x, p->last_rect.y, p->last_rect.w, p->last_rect.h);
        int const on_grip =
            dbg_panel_has_grip(p) && dbg_point_in_rect(x, y, dbg_grip_rect(ui, p->last_rect));
        if( dbg_point_in_rect(x, y, body) && !on_grip )
            return 0;
    }
    return 1;
}

/**
 * Topmost panel under the point, or -1: the one drawn last there, by the
 * stacking order Build used (dbg_z_order), not by the array.
 */
static int
dbg_panel_at(struct ToriRSChrome const* ui, int x, int y)
{
    {
        /* Under a modal there is one panel: the dialog. */
        int const modal = ToriRSChrome_ModalPanel(ui);
        if( modal >= 0 )
        {
            struct ToriRSChromePanel const* m = &ui->panels[modal];
            return m->last_rect.w > 0 &&
                           dbg_point_in(
                               x, y, m->last_rect.x, m->last_rect.y, m->last_rect.w,
                               m->last_rect.h)
                       ? modal
                       : -1;
        }
    }
    return dbg_furniture_at(ui, DBG_AT_PANEL, x, y);
}

/**
 * Topmost panel whose BOX holds the point, hollow or not, or -1: what
 * dbg_panel_at answers plus the one place it answers "nobody" on purpose, a
 * hollow panel's body. For the gesture that takes a window by ANY part of it
 * (Shift+Alt+drag) -- the body the host draws in is still part of the window
 * being moved. Nothing under a modal but the dialog, as everywhere.
 */
static int
dbg_panel_box_at(struct ToriRSChrome const* ui, int x, int y)
{
    int z_order[TORIRS_CHROME_MAX_PANELS];
    int z_count;

    if( ToriRSChrome_ModalPanel(ui) >= 0 )
        return dbg_panel_at(ui, x, y);
    z_count = dbg_z_order(ui, z_order);
    for( int z = z_count - 1; z >= 0; z-- )
    {
        struct ToriRSChromePanel const* p = &ui->panels[z_order[z]];

        if( !p->visible || p->last_rect.w <= 0 )
            continue;
        if( dbg_point_in_rect(x, y, p->last_rect) )
            return z_order[z];
    }
    return -1;
}

/**
 * The title bar's box, off `last_rect`. Zero for a panel with no title.
 *
 * ONE answer, shared by the in-canvas header drag and by the OS window's drag
 * region. They are the same bar and they are handles for two different windows;
 * two copies of this arithmetic is how one of them ends up grabbing a band the
 * title is not drawn in.
 *
 * Off LAST_RECT rather than the live x/y for the drag's sake: mid-drag the
 * panel's own fields have already moved, and the bar that was grabbed is the
 * one that was drawn.
 */
static struct ToriRSChromeRect
dbg_panel_title_rect(struct ToriRSChrome const* ui, struct ToriRSChromePanel const* p)
{
    struct ToriRSChromeRect r = { 0, 0, 0, 0 };

    assert(ui);
    assert(p);
    if( !p->title[0] || p->last_rect.w <= 0 )
        return r;
    r.x = p->last_rect.x + DBG_RULE;
    r.y = p->last_rect.y + DBG_RULE;
    r.w = p->last_rect.w - 2 * DBG_RULE;
    /* Down to the BOTTOM of the black bar, borders included. dbg_build_window
     * draws that bar at the panel's inner edge -- p->y + `edge` -- so a handle
     * one line box tall measured from the outer edge stops short of it by the
     * frame's thickness on a framed panel: the grab band lands on the top
     * border and the bar's first few rows, and the rest of the bar, which is
     * the whole of what the user is aiming at, does nothing. */
    r.h = (dbg_panel_is_framed(ui, p) ? DBG_FRAME : DBG_RULE) - DBG_RULE +
          ToriRSChrome_FontLineBoxQ(ui->theme.font_title, ui->scale_q);
    return r;
}

/**
 * Panel whose HEADER BAR is under the point, or -1.
 *
 * The header is the drag handle, so this is deliberately narrower than
 * dbg_panel_at: only the title strip, and only on a panel that has a title to
 * strip. A menu-style panel is not draggable -- it is a popup that appears
 * where it was asked for and closes on the next click, so a handle on it would
 * be a handle on something with no persistent position to move.
 */
static int
dbg_panel_header_at(struct ToriRSChrome const* ui, int x, int y)
{
    return dbg_furniture_at(ui, DBG_AT_HEADER, x, y);
}

/**
 * Panel whose RESIZE GRIP is under the point, or -1.
 *
 * Hit off `last_rect`, not the live x/y: mid-drag the panel's own fields have
 * already moved and the grip that was grabbed is the one that was drawn.
 */
static int
dbg_panel_grip_at(struct ToriRSChrome const* ui, int x, int y)
{
    return dbg_furniture_at(ui, DBG_AT_GRIP, x, y);
}

/**
 * Put a panel's bottom-right corner at (`right`, `bottom`).
 *
 * The origin does not move -- that is the whole reason the grip is in this
 * corner rather than another: a bottom-right drag is two independent clamps on
 * the size and nothing else, where any other corner also has to walk x or y
 * and can drift the edge the user is not touching.
 *
 * Both `fixed_w` and `fixed_h` are written, which is what pins the result
 * against the next Build's content sizing.
 */
static void
dbg_panel_resize_to(struct ToriRSChrome* ui, int panel, int right, int bottom)
{
    struct ToriRSChromePanel* p = &ui->panels[panel];
    int w = right - p->x;
    int h = bottom - p->y;

    if( w < DBG_MIN_PANEL_W )
        w = DBG_MIN_PANEL_W;
    if( h < DBG_MIN_PANEL_H )
        h = DBG_MIN_PANEL_H;
    if( p->fixed_w == w && p->fixed_h == h )
        return;
    /* Same reason the move damages: the strip a shrinking panel just uncovered
     * is stale, and only damage tells the host to repaint it. */
    dbg_damage_add(ui, p->last_rect);
    p->fixed_w = w;
    p->fixed_h = h;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

/** Move a panel, invalidating both the box it left and the one it now covers. */
static void
dbg_panel_move_to(struct ToriRSChrome* ui, int panel, int x, int y)
{
    struct ToriRSChromePanel* p = &ui->panels[panel];

    if( p->x == x && p->y == y )
        return;
    /* The vacated box has to repaint too, or the panel smears across the
     * screen on every drag frame -- damage is the only thing telling the host
     * that those pixels are now stale. */
    dbg_damage_add(ui, p->last_rect);
    p->x = x;
    p->y = y;
    /* A dialog the user moved stays where they put it. */
    p->modal_centred = 0;
    dbg_change_panel(ui, panel, TORIRS_CHROME_CHANGE_PANEL_RECT);
    dbg_dirty_panel(ui, panel);
}

/**
 * Carry the edges ui->resize_edges names by the pointer's travel since the
 * press, from the box the resize was taken from. The edge opposite a moved
 * one stays put; a box at its minimum stops the moved edge rather than
 * pushing the other. The grip's minimum is the chrome's own floor; an edge
 * drag's is a usable panel (but never more than the box it started as).
 */
static void
dbg_panel_resize_edges(struct ToriRSChrome* ui, int panel, int x, int y)
{
    int const e = ui->resize_edges;
    int const dx = x - ui->resize_press_x;
    int const dy = y - ui->resize_press_y;
    int left = ui->resize_from_x;
    int top = ui->resize_from_y;
    int right = ui->resize_from_x + ui->resize_from_w;
    int bottom = ui->resize_from_y + ui->resize_from_h;
    int min_w = DBG_MIN_PANEL_W;
    int min_h = DBG_MIN_PANEL_H;

    /* A compound's floor is its root (the strip) over the least a window
     * can be: the child never shrinks under the parent's bottom. */
    if( ui->resize_child >= 0 )
        min_h += dbg_window_height(ui, &ui->panels[panel]);
    if( e != (TORIRS_CHROME_EDGE_RIGHT | TORIRS_CHROME_EDGE_BOTTOM) )
    {
        if( min_w < DBG_PX(120) )
            min_w = DBG_PX(120);
        if( min_h < DBG_PX(64) )
            min_h = DBG_PX(64);
        if( min_w > ui->resize_from_w )
            min_w = ui->resize_from_w;
        if( min_h > ui->resize_from_h )
            min_h = ui->resize_from_h;
        if( min_w < DBG_MIN_PANEL_W )
            min_w = DBG_MIN_PANEL_W;
        if( min_h < DBG_MIN_PANEL_H )
            min_h = DBG_MIN_PANEL_H;
    }
    if( e & TORIRS_CHROME_EDGE_LEFT )
        left += dx;
    if( e & TORIRS_CHROME_EDGE_RIGHT )
        right += dx;
    if( e & TORIRS_CHROME_EDGE_TOP )
        top += dy;
    if( e & TORIRS_CHROME_EDGE_BOTTOM )
        bottom += dy;
    if( right - left < min_w )
    {
        if( e & TORIRS_CHROME_EDGE_LEFT )
            left = right - min_w;
        else
            right = left + min_w;
    }
    if( bottom - top < min_h )
    {
        if( e & TORIRS_CHROME_EDGE_TOP )
            top = bottom - min_h;
        else
            bottom = top + min_h;
    }
    dbg_compound_apply(ui, panel, left, top, right, bottom);
}

/** The box a sized compound (or plain sized window) stands at, from its live
 *  fields: 0 when it has no hand-set size to speak of. */
static int
dbg_compound_box(
    struct ToriRSChrome const* ui,
    int root,
    int* out_left,
    int* out_top,
    int* out_right,
    int* out_bottom)
{
    struct ToriRSChromePanel const* p = &ui->panels[root];
    int const child = dbg_attach_child(ui, root);
    int h;

    if( p->fixed_w <= 0 )
        return 0;
    if( child >= 0 )
    {
        if( ui->panels[child].fixed_h <= 0 )
            return 0;
        h = dbg_window_height(ui, p) + ui->panels[child].fixed_h;
    }
    else
    {
        if( p->fixed_h <= 0 )
            return 0;
        h = p->fixed_h;
    }
    *out_left = p->x;
    *out_top = p->y;
    *out_right = p->x + p->fixed_w;
    *out_bottom = p->y + h;
    return 1;
}

static void
dbg_compound_apply(struct ToriRSChrome* ui, int root, int left, int top, int right, int bottom)
{
    struct ToriRSChromePanel* p = &ui->panels[root];
    int const child = dbg_attach_child(ui, root);
    int root_h;
    int h;

    assert(ui->panels[root].attach_to < 0);
    if( left != p->x || top != p->y )
        dbg_panel_move_to(ui, root, left, top);
    if( child < 0 )
    {
        dbg_panel_resize_to(ui, root, right, bottom);
        return;
    }
    /* The root keeps its content height (a title bar and a strip); the
     * width is the compound's, the child's height whatever is left. */
    if( p->fixed_w != right - left )
    {
        dbg_damage_add(ui, p->last_rect);
        p->fixed_w = right - left;
        dbg_change_panel(ui, root, TORIRS_CHROME_CHANGE_PANEL_RECT);
        dbg_dirty_panel(ui, root);
    }
    root_h = dbg_window_height(ui, p);
    h = bottom - top - root_h;
    if( h < DBG_MIN_PANEL_H )
        h = DBG_MIN_PANEL_H;
    {
        struct ToriRSChromePanel* c = &ui->panels[child];
        if( c->fixed_w != right - left || c->fixed_h != h )
        {
            dbg_damage_add(ui, c->last_rect);
            c->fixed_w = right - left;
            c->fixed_h = h;
            dbg_change_panel(ui, child, TORIRS_CHROME_CHANGE_PANEL_RECT);
            dbg_dirty_panel(ui, child);
        }
    }
}

int
ToriRSChrome_PanelEdgeAt(struct ToriRSChrome const* ui, int x, int y, int* out_panel)
{
    int z_order[TORIRS_CHROME_MAX_PANELS];
    int z_count;

    assert(ui);
    assert(out_panel);
    *out_panel = -1;
    /* Down the stacking order, like every other hit test. The owner here is
     * the topmost panel whose BOX holds the point, hollow or not: a window's
     * border band reaches a few pixels into a hollow body, and those pixels
     * resize the window they belong to. */
    z_count = dbg_z_order(ui, z_order);
    for( int z = z_count - 1; z >= 0; z-- )
    {
        int const i = z_order[z];
        struct ToriRSChromePanel const* p = &ui->panels[i];
        struct ToriRSChromeRect r = p->last_rect;
        /* The window's own border: the frame where it wears one, never less
         * than a band a pointer can find. */
        int band = dbg_panel_is_framed(ui, p) ? DBG_FRAME : DBG_RULE;
        int edges = 0;

        if( !p->visible || r.w <= 0 )
            continue;
        if( !dbg_point_in_rect(x, y, r) )
            continue;
        /* The topmost panel under the point owns it: a press inside it is
         * never a resize of a window beneath. A compound is one window to
         * this: its outline is the pair's, its grip the member's that has
         * one (the group's shown window), its dock the root's -- and the
         * seam between parent and child is not an edge of anything. */
        {
            int const root = dbg_attach_root(ui, i);
            int const child = dbg_attach_child(ui, root);
            struct ToriRSChromePanel const* gripped = &ui->panels[child >= 0 ? child : root];
            if( p->style != TORIRS_CHROME_PANEL_WINDOW || !dbg_panel_has_grip(gripped)
                || ui->panels[root].dock != TORIRS_CHROME_DOCK_NONE || p->modal )
                return 0;
            r = dbg_panel_extent(ui, root);
            if( band < DBG_PX(4) )
                band = DBG_PX(4);
            if( x < r.x + band )
                edges |= TORIRS_CHROME_EDGE_LEFT;
            else if( x >= r.x + r.w - band )
                edges |= TORIRS_CHROME_EDGE_RIGHT;
            if( y < r.y + band )
                edges |= TORIRS_CHROME_EDGE_TOP;
            else if( y >= r.y + r.h - band )
                edges |= TORIRS_CHROME_EDGE_BOTTOM;
            if( edges )
                *out_panel = root;
        }
        return edges;
    }
    return 0;
}

/* ---- snapping a dropped panel ----------------------------------------------
 *
 * Runs once, on the release that ends a title drag or a grip resize: the panel
 * moved freely while held, and only where it was let go is adjusted. Edges win
 * over the grid -- a panel dropped beside another should touch it, not stop a
 * few pixels short on a grid line -- and the grid takes whatever no edge
 * claimed, so an origin in open space still lands somewhere tidy.
 */

/** Panels a dropped one snaps against: visible, built, floating windows,
 *  toolbars and menu bars. Popup menus and modals come and go over the
 *  layout and are not part of it. */
static int
dbg_snap_neighbour(struct ToriRSChrome const* ui, int panel, int other)
{
    struct ToriRSChromePanel const* o = &ui->panels[other];

    if( other == panel || !o->visible || o->modal || o->last_rect.w <= 0 || o->last_rect.h <= 0 )
        return 0;
    return o->style == TORIRS_CHROME_PANEL_WINDOW || o->style == TORIRS_CHROME_PANEL_TOOLBAR ||
           o->style == TORIRS_CHROME_PANEL_MENUBAR;
}

/** Nearest multiple of `grid` (floor-based, so negative origins round too). */
static int
dbg_snap_round(int v, int grid)
{
    int const q = (v >= 0 ? v + grid / 2 : v - grid + 1 + grid / 2) / grid;
    return q * grid;
}

/**
 * Offer one snap: the edge now at `edge` would move to `at`, which puts the
 * box's origin at `lo_if`. Kept when it is the closest offer so far and
 * inside the tolerance.
 */
static void
dbg_snap_offer(int edge, int at, int lo_if, int tolerance, int* best, int* best_d)
{
    int const d = edge > at ? edge - at : at - edge;
    if( d <= tolerance && d < *best_d )
    {
        *best = lo_if;
        *best_d = d;
    }
}

/**
 * One axis of a moved box: `lo` and `len` along the axis, `cross_lo` and
 * `cross_len` across it. Returns the new `lo`. Abutting a neighbour (my near
 * edge on its far one, or my far edge on its near one) counts only when the
 * two overlap across the axis; aligning with its matching edge only when they
 * touch across it (stacked in a column, or side by side in a row).
 */
static int
dbg_snap_axis_move(
    struct ToriRSChrome const* ui,
    int panel,
    int horizontal,
    int lo,
    int len,
    int cross_lo,
    int cross_len)
{
    int const extent = horizontal ? ui->surface_w : ui->surface_h;
    int const tol = ui->snap_tolerance;
    int best = lo;
    int best_d = tol + 1;

    dbg_snap_offer(lo, 0, 0, tol, &best, &best_d);
    if( extent > 0 )
        dbg_snap_offer(lo + len, extent, extent - len, tol, &best, &best_d);
    for( int i = 0; i < ui->panel_count; i++ )
    {
        struct ToriRSChromeRect const r = ui->panels[i].last_rect;
        int const o_lo = horizontal ? r.x : r.y;
        int const o_hi = o_lo + (horizontal ? r.w : r.h);
        int const oc_lo = horizontal ? r.y : r.x;
        int const oc_hi = oc_lo + (horizontal ? r.h : r.w);

        if( !dbg_snap_neighbour(ui, panel, i) )
            continue;
        if( cross_lo < oc_hi && oc_lo < cross_lo + cross_len )
        {
            dbg_snap_offer(lo, o_hi, o_hi, tol, &best, &best_d);
            dbg_snap_offer(lo + len, o_lo, o_lo - len, tol, &best, &best_d);
        }
        if( cross_lo <= oc_hi + tol && oc_lo <= cross_lo + cross_len + tol )
        {
            dbg_snap_offer(lo, o_lo, o_lo, tol, &best, &best_d);
            dbg_snap_offer(lo + len, o_hi, o_hi - len, tol, &best, &best_d);
        }
    }
    return best_d <= tol ? best : dbg_snap_round(lo, ui->snap_grid);
}

/**
 * One axis of a resized box: the far edge at `hi` moves, `lo` stays. Returns
 * the new length. Edges as for a move, but only the far edge is offered;
 * otherwise the LENGTH rounds to the grid (never below one cell).
 */
static int
dbg_snap_axis_size(
    struct ToriRSChrome const* ui,
    int panel,
    int horizontal,
    int lo,
    int hi,
    int cross_lo,
    int cross_len)
{
    int const extent = horizontal ? ui->surface_w : ui->surface_h;
    int const tol = ui->snap_tolerance;
    int best = hi;
    int best_d = tol + 1;
    int len;

    if( extent > 0 )
        dbg_snap_offer(hi, extent, extent, tol, &best, &best_d);
    for( int i = 0; i < ui->panel_count; i++ )
    {
        struct ToriRSChromeRect const r = ui->panels[i].last_rect;
        int const o_lo = horizontal ? r.x : r.y;
        int const o_hi = o_lo + (horizontal ? r.w : r.h);
        int const oc_lo = horizontal ? r.y : r.x;
        int const oc_hi = oc_lo + (horizontal ? r.h : r.w);

        if( !dbg_snap_neighbour(ui, panel, i) || o_lo <= lo )
            continue;
        if( cross_lo < oc_hi && oc_lo < cross_lo + cross_len )
            dbg_snap_offer(hi, o_lo, o_lo, tol, &best, &best_d);
        if( cross_lo <= oc_hi + tol && oc_lo <= cross_lo + cross_len + tol )
            dbg_snap_offer(hi, o_hi, o_hi, tol, &best, &best_d);
    }
    if( best_d <= tol )
        return best - lo;
    len = dbg_snap_round(hi - lo, ui->snap_grid);
    return len < ui->snap_grid ? ui->snap_grid : len;
}

/** The release of a title drag: snap the panel's origin (both axes against
 *  the box it was dropped in). */
static void
dbg_panel_snap_drop(struct ToriRSChrome* ui, int panel)
{
    struct ToriRSChromePanel const* p = &ui->panels[panel];
    /* The compound's outline: a group snaps by its window's bottom edge,
     * not its strip's. */
    struct ToriRSChromeRect const extent = dbg_panel_extent(ui, panel);
    int const w = extent.w;
    int const h = extent.h;
    int x;
    int y;

    if( ui->snap_grid <= 0 || p->dock != TORIRS_CHROME_DOCK_NONE || w <= 0 || h <= 0 )
        return;
    x = dbg_snap_axis_move(ui, panel, 1, p->x, w, p->y, h);
    y = dbg_snap_axis_move(ui, panel, 0, p->y, h, x, w);
    dbg_panel_move_to(ui, panel, x, y);
}

/** The release of a grip resize: snap the dragged right and bottom edges. */
static void
dbg_panel_snap_size(struct ToriRSChrome* ui, int panel)
{
    struct ToriRSChromePanel const* p = &ui->panels[panel];
    int left;
    int top;
    int right;
    int bottom;
    int w;
    int h;

    if( ui->snap_grid <= 0 || p->dock != TORIRS_CHROME_DOCK_NONE
        || !dbg_compound_box(ui, panel, &left, &top, &right, &bottom) )
        return;
    w = dbg_snap_axis_size(ui, panel, 1, left, right, top, bottom - top);
    h = dbg_snap_axis_size(ui, panel, 0, top, bottom, left, w);
    dbg_compound_apply(ui, panel, left, top, left + w, top + h);
}

/** Round `v` to the nearest multiple of `grid`. */
static int
dbg_round_to_grid(int v, int grid)
{
    return grid > 0 ? (v + grid / 2) / grid * grid : v;
}

/**
 * Snap a released resize. The grip (RIGHT|BOTTOM) keeps the neighbour-edge
 * and grid snap it always had; an edge or corner drag rounds each edge it
 * MOVED to the grid and leaves the others exactly where they were, so a
 * left-edge drag never walks the right edge.
 */
static void
dbg_panel_snap_edges(struct ToriRSChrome* ui, int panel)
{
    struct ToriRSChromePanel const* p = &ui->panels[panel];
    int const e = ui->resize_edges;
    int left;
    int top;
    int right;
    int bottom;

    if( e == (TORIRS_CHROME_EDGE_RIGHT | TORIRS_CHROME_EDGE_BOTTOM) )
    {
        dbg_panel_snap_size(ui, panel);
        return;
    }
    if( ui->snap_grid <= 0 || p->dock != TORIRS_CHROME_DOCK_NONE
        || !dbg_compound_box(ui, panel, &left, &top, &right, &bottom) )
        return;
    if( e & TORIRS_CHROME_EDGE_LEFT )
        left = dbg_round_to_grid(left, ui->snap_grid);
    if( e & TORIRS_CHROME_EDGE_TOP )
        top = dbg_round_to_grid(top, ui->snap_grid);
    if( e & TORIRS_CHROME_EDGE_RIGHT )
        right = dbg_round_to_grid(right, ui->snap_grid);
    if( e & TORIRS_CHROME_EDGE_BOTTOM )
        bottom = dbg_round_to_grid(bottom, ui->snap_grid);
    if( right - left < DBG_MIN_PANEL_W || bottom - top < DBG_MIN_PANEL_H )
        return;
    dbg_compound_apply(ui, panel, left, top, right, bottom);
}

void
ToriRSChrome_SetSnap(struct ToriRSChrome* ui, int grid, int tolerance)
{
    assert(ui);
    assert(grid >= 0);
    assert(tolerance >= 0);
    ui->snap_grid = grid;
    ui->snap_tolerance = tolerance;
}

/* ---- panel scrolling ------------------------------------------------------
 *
 * The bar is geometry, not a widget: it belongs to the panel the way the resize
 * grip does, so it is hit off `last_rect` for the same reason the grip is --
 * mid-drag the panel's live fields may already have moved, and what was grabbed
 * is what was drawn.
 */

/** Does this panel currently have a bar? Answered from the last Build. */
static int
dbg_panel_scrolls(struct ToriRSChromePanel const* p)
{
    return p->scrollable && p->view_h > 0 && p->content_h > p->view_h;
}

/**
 * The panel's scrollbar box, or an empty rect when it has none.
 *
 * Built from the origin and view height Build resolved, not from the
 * header/strip/footer metrics all over again -- the bar has to sit exactly over
 * the window the rows scroll inside, and two derivations of the same band drift
 * the moment either end of it grows a new piece of chrome.
 */
static struct ToriRSChromeRect
dbg_panel_scrollbar_rect(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromeRect r = { 0, 0, 0, 0 };
    struct ToriRSChromePanel const* p = &ui->panels[panel];

    if( !p->visible || p->last_rect.w <= 0 || !dbg_panel_scrolls(p) )
        return r;
    r.x = p->last_rect.x + p->last_rect.w - DBG_RULE - DBG_PAD_X - DBG_SCROLL_W;
    r.y = p->content_y;
    r.w = DBG_SCROLL_W;
    r.h = p->view_h;
    return r;
}

/* Defined with the docking code in the widgets half. */
static struct ToriRSChromeRect
dbg_split_band(struct ToriRSChrome const* ui, struct ToriRSChromePanel const* p);

/** Whether panel `i`'s `kind` piece (enum DbgFurniture) holds (x, y). */
static int
dbg_furniture_has(struct ToriRSChrome const* ui, int kind, int i, int x, int y)
{
    struct ToriRSChromePanel const* p = &ui->panels[i];

    switch( kind )
    {
    case DBG_AT_PANEL:
        return dbg_panel_covers(ui, p, x, y);
    case DBG_AT_CLOSE:
        return dbg_point_in_rect(x, y, dbg_panel_close_rect(ui, i));
    case DBG_AT_POPOUT:
        return dbg_point_in_rect(x, y, dbg_panel_popout_rect(ui, i));
    case DBG_AT_DOCK:
        return dbg_point_in_rect(x, y, dbg_panel_dock_rect(ui, i));
    case DBG_AT_HEADER:
        return p->style == TORIRS_CHROME_PANEL_WINDOW &&
               dbg_point_in_rect(x, y, dbg_panel_title_rect(ui, p));
    case DBG_AT_GRIP:
        return p->style == TORIRS_CHROME_PANEL_WINDOW && dbg_panel_has_grip(p) &&
               dbg_point_in_rect(x, y, dbg_grip_rect(ui, p->last_rect));
    case DBG_AT_SCROLLBAR:
        return dbg_point_in_rect(x, y, dbg_panel_scrollbar_rect(ui, i));
    case DBG_AT_SPLIT:
        return dbg_point_in_rect(x, y, dbg_split_band(ui, p));
    default:
        assert(0 && "dbg_furniture_has: not an enum DbgFurniture");
        return 0;
    }
}

static int
dbg_furniture_at(struct ToriRSChrome const* ui, int kind, int x, int y)
{
    int z_order[TORIRS_CHROME_MAX_PANELS];
    int const z_count = dbg_z_order(ui, z_order);

    for( int z = z_count - 1; z >= 0; z-- )
    {
        int const i = z_order[z];
        struct ToriRSChromePanel const* p = &ui->panels[i];

        if( !p->visible || p->last_rect.w <= 0 )
            continue;
        /* The piece first, the cover second: a panel's own furniture can lie
         * where the panel does not cover (a hollow window's grip), and it is
         * still that panel's. */
        if( dbg_furniture_has(ui, kind, i, x, y) )
            return i;
        /* Whatever is under this panel here cannot be reached through it. */
        if( dbg_panel_covers(ui, p, x, y) )
            return -1;
    }
    return -1;
}

/** Rows one wheel notch moves a panel's content by. */
#define DBG_WHEEL_ROWS 3

/**
 * How far one notch of the wheel scrolls `panel`, in surface pixels: three
 * rows -- the row height and the gap under it, at the current scale, so the
 * fourth row lands exactly where the first was -- and never more than the
 * view, so a panel shorter than three rows pages instead of skipping rows.
 *
 * It was one line box of the row face (12 px, 16 with the body face): less
 * than ONE row a notch, where every desktop list moves three (2026-11-09).
 * The precise scroll does not come through here (ToriRSChrome_Scroll moves
 * the pixels it is given).
 */
static int
dbg_panel_wheel_step(struct ToriRSChrome const* ui, int panel)
{
    struct ToriRSChromePanel const* p = &ui->panels[panel];
    int step = DBG_WHEEL_ROWS * (DBG_ROW_H + DBG_ROW_GAP);

    if( p->view_h > 0 && step > p->view_h )
        step = p->view_h;
    return step > 0 ? step : 1;
}

/** Move a panel's scroll to `scroll` px, clamped. @return 1 if it moved. */
static int
dbg_panel_scroll_to(struct ToriRSChrome* ui, int panel, int scroll)
{
    struct ToriRSChromePanel* p = &ui->panels[panel];
    int const max_scroll = p->content_h - p->view_h;

    if( scroll > max_scroll )
        scroll = max_scroll;
    if( scroll < 0 )
        scroll = 0;
    if( p->scroll_y == scroll )
        return 0;
    p->scroll_y = scroll;
    dbg_dirty_panel(ui, panel);
    return 1;
}

int
ToriRSChrome_PanelShowWidget(struct ToriRSChrome* ui, int widget)
{
    struct ToriRSChromeWidget const* w;
    struct ToriRSChromePanel const* p;
    int top;
    int below;

    assert(ui);
    assert(dbg_valid_widget(ui, widget));
    w = &ui->widgets[widget];
    p = &ui->panels[w->panel];
    /* Not the row's own h: Build leaves 0 there while it is out of view. */
    top = w->y - p->content_y;
    below = top + dbg_widget_height(ui, w) - p->view_h;
    if( below > top )
        below = top;
    if( top < 0 )
        return dbg_panel_scroll_to(ui, w->panel, p->scroll_y + top);
    return below > 0 && dbg_panel_scroll_to(ui, w->panel, p->scroll_y + below);
}

/**
 * Press on a panel's bar: an arrow steps, the track pages, the grip starts a
 * drag. @return 1 when the press belonged to a bar.
 */
static int
dbg_panel_scroll_press(struct ToriRSChrome* ui, int x, int y)
{
    /* The one panel whose bar is under the point and not under another
     * panel there: a bar covered by a floating window is not pressed
     * through it. */
    int const i = dbg_furniture_at(ui, DBG_AT_SCROLLBAR, x, y);

    if( i >= 0 )
    {
        struct ToriRSChromeRect const bar = dbg_panel_scrollbar_rect(ui, i);
        struct ToriRSChromePanel* p = &ui->panels[i];
        struct DbgScrollGeom g;
        int const step = ToriRSChrome_FontLineBoxQ(ui->theme.font_row, ui->scale_q);

        if( y < bar.y + DBG_SCROLL_W )
        {
            dbg_panel_scroll_to(ui, i, p->scroll_y - step);
            return 1;
        }
        if( y >= bar.y + bar.h - DBG_SCROLL_W )
        {
            dbg_panel_scroll_to(ui, i, p->scroll_y + step);
            return 1;
        }
        if( !dbg_scroll_geom(
                bar, p->content_h, p->view_h, p->scroll_y, DBG_SCROLL_W, DBG_SCROLL_GRIP_MIN, &g) )
            return 1;
        if( y >= g.grip_y && y < g.grip_y + g.grip_h )
        {
            ui->scroll_panel = i;
            ui->scroll_grab = y - g.grip_y;
            return 1;
        }
        /* Above or below the grip: page by a viewful, the desktop convention. */
        dbg_panel_scroll_to(
            ui, i, y < g.grip_y ? p->scroll_y - p->view_h : p->scroll_y + p->view_h);
        return 1;
    }
    return 0;
}

/** Continue a panel grip drag: put the grip's top under the held grab point. */
static void
dbg_panel_scroll_drag_to(struct ToriRSChrome* ui, int y)
{
    int const panel = ui->scroll_panel;
    struct ToriRSChromePanel* p;
    struct ToriRSChromeRect bar;
    struct DbgScrollGeom g;
    int travel;

    if( !dbg_valid_panel(ui, panel) )
        return;
    p = &ui->panels[panel];
    bar = dbg_panel_scrollbar_rect(ui, panel);
    if( bar.w <= 0 )
        return;
    if( !dbg_scroll_geom(
            bar, p->content_h, p->view_h, p->scroll_y, DBG_SCROLL_W, DBG_SCROLL_GRIP_MIN, &g) )
        return;
    travel = g.track_h - g.grip_h;
    if( travel <= 0 )
        return;
    dbg_panel_scroll_to(
        ui, panel, (y - ui->scroll_grab - g.track_y) * (p->content_h - p->view_h) / travel);
}

int
ToriRSChrome_HasVisiblePanel(struct ToriRSChrome const* ui)
{
    assert(ui);
    for( int i = 0; i < ui->panel_count; i++ )
        if( ui->panels[i].visible )
            return 1;
    return 0;
}

int
ToriRSChrome_HitTest(struct ToriRSChrome const* ui, int x, int y)
{
    int panel;

    assert(ui);
    panel = dbg_panel_at(ui, x, y);
    if( panel < 0 )
        return -1;
    for( int w = ui->panels[panel].first_widget; w >= 0; w = ui->widgets[w].next )
    {
        struct ToriRSChromeWidget const* wd = &ui->widgets[w];
        if( !dbg_widget_shown(ui, wd) || wd->kind == TORIRS_CHROME_W_SEPARATOR ||
            wd->kind == TORIRS_CHROME_W_LABEL )
            continue;
        if( dbg_point_in(x, y, wd->x, wd->y, wd->w, wd->h) )
            return w;
    }
    return -1;
}

/**
 * Row of the open dropdown list under a point, or -1.
 *
 * The list is not made of widgets, so it is not part of the widget hit test —
 * it is a view on the borrowed `options` array, and its rows are addressed by
 * index. Every mouse entry point asks this FIRST, because an open list sits
 * over whatever panel is beneath it and must take the click.
 */
static int
dbg_dropdown_row_at(struct ToriRSChrome const* ui, int x, int y)
{
    struct ToriRSChromeRect rect;
    struct ToriRSChromeRect bar;
    struct ToriRSChromeWidget const* w;
    int row;
    int rows;

    if( ui->dropdown_open < 0 )
        return -1;
    rect = dbg_dropdown_rect(ui);
    if( rect.w <= 0 || !dbg_point_in(x, y, rect.x, rect.y, rect.w, rect.h) )
        return -1;
    /* The bar is inside the list, so its column is not a row. Without this a
     * press on the grip would also be a press on whatever option it covers,
     * and releasing the drag would pick that option. */
    bar = dbg_dropdown_scrollbar_rect(ui);
    if( bar.w > 0 && dbg_point_in(x, y, bar.x, bar.y, bar.w, bar.h) )
        return -1;

    w = &ui->widgets[ui->dropdown_open];
    rows = dbg_dropdown_rows(ui);
    row = (y - rect.y - DBG_DROP_LIST_PAD) / DBG_DROP_ROW_H;
    if( row < 0 || row >= rows || w->scroll + row >= w->option_count )
        return -1;
    return row;
}

/** Move the open list to `scroll`, damaging it if that changed anything. */
static int
dbg_dropdown_scroll_to(struct ToriRSChrome* ui, int scroll)
{
    struct ToriRSChromeWidget* w = &ui->widgets[ui->dropdown_open];
    int const before = w->scroll;

    w->scroll = scroll;
    dbg_dropdown_clamp(ui, w);
    if( w->scroll == before )
        return 0;
    ui->dirty = 1;
    dbg_damage_add(ui, dbg_dropdown_rect(ui));
    /* The hovered row is a WINDOW index: the same row number now shows a
     * different option, so whatever was highlighted has moved out from under
     * the cursor. Recomputed by the next move; cleared now so the highlight
     * does not lag a scroll by one event. */
    ui->dropdown_hover_row = -1;
    return 1;
}

/**
 * Take a press on the open list's scrollbar.
 *
 * Returns 0 when the point is not on a bar, so the caller falls through to the
 * rows. The three regions are the ones the reference wires up in ~script31: an
 * arrow at each end steps a row (`script32`/`script33`), the grip drags
 * (`script35`), and the track pages (`script34`).
 */
static int
dbg_dropdown_scroll_press(struct ToriRSChrome* ui, int x, int y)
{
    struct ToriRSChromeRect bar;
    struct DbgScrollGeom g;
    struct ToriRSChromeWidget const* w;
    int content;
    int view;
    int offset;

    if( ui->dropdown_open < 0 )
        return 0;
    bar = dbg_dropdown_scrollbar_rect(ui);
    if( bar.w <= 0 || !dbg_point_in(x, y, bar.x, bar.y, bar.w, bar.h) )
        return 0;

    w = &ui->widgets[ui->dropdown_open];
    dbg_dropdown_scroll_px(ui, &content, &view, &offset);
    if( !dbg_scroll_geom(bar, content, view, offset, DBG_SCROLL_W, DBG_SCROLL_GRIP_MIN, &g) )
        return 1;

    if( y < g.track_y )
        dbg_dropdown_scroll_to(ui, w->scroll - 1);
    else if( y >= bar.y + bar.h - DBG_SCROLL_W )
        dbg_dropdown_scroll_to(ui, w->scroll + 1);
    else if( y < g.grip_y )
        dbg_dropdown_scroll_to(ui, w->scroll - dbg_dropdown_rows(ui));
    else if( y >= g.grip_y + g.grip_h )
        dbg_dropdown_scroll_to(ui, w->scroll + dbg_dropdown_rows(ui));
    else
    {
        ui->dropdown_scroll_drag = 1;
        ui->dropdown_scroll_grab = y - g.grip_y;
    }
    return 1;
}

/** Follow a grip drag: put the grabbed point of the grip back under the cursor. */
static void
dbg_dropdown_scroll_drag_to(struct ToriRSChrome* ui, int y)
{
    struct ToriRSChromeRect bar;
    struct DbgScrollGeom g;
    int content;
    int view;
    int offset;
    int travel;
    int range;

    assert(ui->dropdown_open >= 0);
    bar = dbg_dropdown_scrollbar_rect(ui);
    dbg_dropdown_scroll_px(ui, &content, &view, &offset);
    if( bar.w <= 0 ||
        !dbg_scroll_geom(bar, content, view, offset, DBG_SCROLL_W, DBG_SCROLL_GRIP_MIN, &g) )
    {
        ui->dropdown_scroll_drag = 0;
        return;
    }

    /* Invert dbg_scroll_geom: the grip's top travels (track_h - grip_h) over a
     * scroll range of (content - view), so a wanted top maps back to a wanted
     * offset. Rounded to the nearest row on the way out, because this list
     * scrolls by rows -- a pixel offset it cannot hold would make the grip
     * drift away from the cursor as the drag went on. */
    travel = g.track_h - g.grip_h;
    range = content - view;
    if( travel <= 0 || range <= 0 )
        return;
    offset = (y - ui->dropdown_scroll_grab - g.track_y) * range / travel;
    dbg_dropdown_scroll_to(
        ui, (offset + DBG_DROP_ROW_H / 2) / (DBG_DROP_ROW_H > 0 ? DBG_DROP_ROW_H : 1));
}

/** Close the open list, damaging the area it occupied. */
static void
dbg_dropdown_close(struct ToriRSChrome* ui)
{
    if( ui->dropdown_open < 0 )
        return;
    dbg_damage_add(ui, dbg_dropdown_rect(ui));
    dbg_dirty_widget(ui, ui->dropdown_open);
    ui->dropdown_open = -1;
    ui->dropdown_hover_row = -1;
    /* The grip cannot outlive the list it scrolls: a drag left armed here
     * would move the NEXT list the moment one opened. */
    ui->dropdown_scroll_drag = 0;
    ui->dirty = 1;
}

int
ToriRSChrome_MouseMove(struct ToriRSChrome* ui, int x, int y)
{
    int hit;

    assert(ui);

    /* Recorded before any early return: a strip's hovered TAB is resolved from
     * the position at draw time, and a move that a drag consumes still moved
     * the cursor. */
    ui->hover_x = x;
    ui->hover_y = y;

    /* The dismissing click's release frame is over: the pointer is heard from
     * again, so it is nobody's until something claims it. */
    if( ui->dismiss_press == 2 )
        ui->dismiss_press = 0;

    /* A knob, a graph or a splitter being dragged owns the pointer outright. */
    if( dbg_ext_mouse_move(ui, x, y) )
        return 1;

    /*
     * The title bar's Close, tracked here for the same reason and with the same
     * "before any early return" placement.
     *
     * It is not a widget -- it is the panel's own chrome, so the widget hover
     * below never names it -- and it changes PICTURE under the cursor rather
     * than gaining an outline. A change of picture that nothing marks dirty is
     * a change that does not get drawn: the pressed art would turn up only on a
     * frame something unrelated had already rebuilt.
     */
    {
        int const panel = dbg_panel_close_at(ui, x, y);

        if( panel != ui->hover_close_panel )
        {
            /* Both panels repaint: the one losing the highlight and the one
             * gaining it, exactly as the widget hover below does. */
            dbg_dirty_panel(ui, ui->hover_close_panel);
            ui->hover_close_panel = panel;
            dbg_dirty_panel(ui, panel);
        }
    }
    {
        int const panel = dbg_panel_popout_at(ui, x, y);

        if( panel != ui->hover_popout_panel )
        {
            dbg_dirty_panel(ui, ui->hover_popout_panel);
            ui->hover_popout_panel = panel;
            dbg_dirty_panel(ui, panel);
        }
    }
    {
        int const panel = dbg_panel_dock_at(ui, x, y);

        if( panel != ui->hover_dock_panel )
        {
            dbg_dirty_panel(ui, ui->hover_dock_panel);
            ui->hover_dock_panel = panel;
            dbg_dirty_panel(ui, panel);
        }
    }

    /* A panel's own grip, held for as long as the button is: same rule as the
     * dropdown's below it, and checked first for the same reason. */
    if( ui->scroll_panel >= 0 )
    {
        if( dbg_valid_panel(ui, ui->scroll_panel) )
        {
            dbg_panel_scroll_drag_to(ui, y);
            return 1;
        }
        ui->scroll_panel = -1;
    }

    /* Ahead of every other claim on the pointer, including the panel drags
     * below: a scrollbar grip is held until it is let go, and the cursor
     * leaving the bar (or the list) does not release it. */
    if( ui->dropdown_scroll_drag )
    {
        if( ui->dropdown_open < 0 )
            ui->dropdown_scroll_drag = 0;
        else
        {
            dbg_dropdown_scroll_drag_to(ui, y);
            return 1;
        }
    }

    /* Ahead of everything, for the same reason the drag is: the pointer
     * belongs to the grip until it is let go. */
    if( ui->resize_panel >= 0 )
    {
        if( !dbg_valid_panel(ui, ui->resize_panel) )
            ui->resize_panel = -1;
        else if( dbg_unmaximise_for_resize(ui, x, y) )
            dbg_panel_resize_edges(ui, ui->resize_panel, x, y);
        return 1;
    }

    /* Ahead of everything: while a panel is held, the pointer belongs to it
     * wherever it has got to, including outside the panel's own box. Hover
     * must not follow the cursor mid-drag or rows light up under a panel the
     * user is carrying. */
    if( ui->drag_panel >= 0 )
    {
        if( !dbg_valid_panel(ui, ui->drag_panel) )
            ui->drag_panel = -1;
        else if( dbg_unmaximise_for_drag(ui, x, y) )
            dbg_panel_move_to(ui, ui->drag_panel, x - ui->drag_grab_x, y - ui->drag_grab_y);
        return 1;
    }

    /* A bar sweep, ahead of hover for the reason every other drag here is: the
     * pointer belongs to the bar it was pressed on until the button comes up,
     * including after it has left the popup. That is what makes both ends of
     * an axis reachable -- see dbg_colorpick_value_at. */
    if( ui->colorpick_drag_bar != TORIRS_CHROME_COLORBAR_NONE )
    {
        if( ui->colorpick_open < 0 )
            ui->colorpick_drag_bar = TORIRS_CHROME_COLORBAR_NONE;
        else
        {
            dbg_colorpick_apply_at(ui, ui->colorpick_drag_bar, x);
            return 1;
        }
    }

    if( dbg_modal_blocks(ui, x, y) )
    {
        /* Behind a dialog nothing hovers: a highlight there would offer a
         * control the next click cannot reach. */
        if( ui->hover >= 0 )
        {
            dbg_dirty_widget(ui, ui->hover);
            ui->hover = -1;
        }
        dbg_ext_hover(ui, -1, x, y);
        return 1;
    }

    if( ui->dropdown_open >= 0 )
    {
        int const row = dbg_dropdown_row_at(ui, x, y);
        if( row != ui->dropdown_hover_row )
        {
            ui->dropdown_hover_row = row;
            ui->dirty = 1;
            dbg_damage_add(ui, dbg_dropdown_rect(ui));
        }
        if( row >= 0 )
            return 1;
    }

    hit = ToriRSChrome_HitTest(ui, x, y);
    if( hit != ui->hover )
    {
        /* Both rows repaint: the one losing the highlight and the one gaining it. */
        dbg_dirty_widget(ui, ui->hover);
        ui->hover = hit;
        dbg_dirty_widget(ui, hit);
    }
    else if( hit >= 0 && (ui->widgets[hit].kind == TORIRS_CHROME_W_TABSTRIP ||
                          ui->widgets[hit].kind == TORIRS_CHROME_W_VLIST ||
                          ui->widgets[hit].kind == TORIRS_CHROME_W_CODE) )
    {
        /* Moving between two tabs of one strip does not change the hovered
         * WIDGET, so the highlight would stick to the tab first entered. The
         * strip is the one widget whose hover lives below handle granularity. */
        dbg_dirty_widget(ui, hit);
    }
    dbg_ext_hover(ui, hit, x, y);
    if( ui->colorpick_open >= 0 && dbg_point_in_rect(x, y, dbg_colorpick_rect(ui)) )
        return 1;
    /* Held after dismissing a list: the drag is the chrome's wherever it goes. */
    if( ui->dismiss_press )
        return 1;
    return dbg_panel_at(ui, x, y) >= 0;
}

/**
 * A press in the one-line text field `widget`: 1 when it is the second press
 * of a double-click there -- the field already holds the focus from the
 * first, and this one came within TORIRS_CHROME_DOUBLE_CLICK_MS and
 * TORIRS_CHROME_DOUBLE_CLICK_SLOP of it -- else it is remembered as the first
 * half of one. The same test a title bar's double-click makes
 * (dbg_title_press), and like it there is none without a clock: a host that
 * never calls ToriRSChrome_Tick presses every press at the same instant.
 */
static int
dbg_field_press(struct ToriRSChrome* ui, int widget, int x, int y)
{
    int const slop = DBG_PX(TORIRS_CHROME_DOUBLE_CLICK_SLOP);

    if( ui->now_ms <= 0 )
        return 0;
    if( ui->field_press_widget == widget && ui->focus == widget &&
        ui->now_ms >= ui->field_press_ms &&
        ui->now_ms - ui->field_press_ms <= TORIRS_CHROME_DOUBLE_CLICK_MS &&
        abs(x - ui->field_press_x) <= slop && abs(y - ui->field_press_y) <= slop )
    {
        ui->field_press_widget = -1;
        return 1;
    }
    ui->field_press_widget = widget;
    ui->field_press_ms = ui->now_ms;
    ui->field_press_x = x;
    ui->field_press_y = y;
    return 0;
}

int
ToriRSChrome_MouseDown(struct ToriRSChrome* ui, int x, int y)
{
    int hit;

    assert(ui);

    /* A new press: whatever the last one dismissed is over. */
    ui->dismiss_press = 0;

    /* Under a modal, a press anywhere but the dialog (or a popup it opened)
     * is consumed into nothing. */
    if( dbg_modal_blocks(ui, x, y) )
    {
        ui->press = -1;
        return 1;
    }

    /*
     * A press inside the open picker belongs to the picker, and starts a
     * sweep; a press anywhere else closes it -- the same dismiss-on-press rule
     * the dropdown list follows, and checked first for the same reason. The
     * popup floats outside its panel's box, so without this the press would
     * fall through to whatever the panel underneath happens to have there.
     */
    if( ui->colorpick_open >= 0 )
    {
        int const bar = dbg_colorpick_bar_at(ui, x, y);
        if( bar != TORIRS_CHROME_COLORBAR_NONE )
        {
            ui->colorpick_drag_bar = bar;
            dbg_colorpick_apply_at(ui, bar, x);
            ui->press = -1;
            return 1;
        }
        if( dbg_point_in_rect(x, y, dbg_colorpick_rect(ui)) )
        {
            /* The popup's own padding: inert, but it must not dismiss either --
             * a click a pixel above a bar should not close the thing you are
             * aiming at. */
            ui->press = -1;
            return 1;
        }
        ToriRSChrome_ColorPickSetOpen(ui, ui->colorpick_open, 0);
    }

    /* A press inside the open list belongs to the list; MouseUp turns it into
     * a selection. A press anywhere else closes it, which is what makes
     * clicking away dismiss rather than select. */
    if( ui->dropdown_open >= 0 )
    {
        /* The bar first: it is inside the list, and a press on it must not be
         * the press that dismisses the list. */
        if( dbg_dropdown_scroll_press(ui, x, y) )
        {
            ui->press = -1;
            return 1;
        }
        if( dbg_dropdown_row_at(ui, x, y) >= 0 )
        {
            ui->press = -1;
            return 1;
        }
        /*
         * The press that dismisses is SPENT on dismissing (2026-11-09). It
         * used to close the list and then carry on as an ordinary press, so
         * clicking the world to shut the File menu also selected the loc under
         * the pointer -- and with a brush armed it would have painted. Now it
         * reaches no widget, starts no drag, and is the chrome's until its
         * release (ToriRSChrome::dismiss_press), wherever on the surface it
         * landed.
         *
         * One press is let through: with a MENU open, a press on another menu
         * title of the same panel. That is how a menu bar is read -- File,
         * then Edit, then View, one click each -- and the release opens the
         * menu pressed. A press on the open menu's own title is not that: it
         * closes the menu, which is what a second click on a title means.
         */
        {
            int const was = ui->dropdown_open;
            int const over = ToriRSChrome_HitTest(ui, x, y);
            int const in_list = dbg_point_in_rect(x, y, dbg_dropdown_rect(ui));
            int const switches =
                !in_list && ui->widgets[was].menu_mode && over >= 0 && over != was &&
                ui->widgets[over].kind == TORIRS_CHROME_W_DROPDOWN && ui->widgets[over].menu_mode &&
                ui->widgets[over].panel == ui->widgets[was].panel;

            dbg_dropdown_close(ui);
            if( !switches )
            {
                ui->dismiss_press = 1;
                ui->press = -1;
                return 1;
            }
        }
    }

    /* A press inside a floating window brings it to the front of the floating
     * windows, whatever in it was pressed: the window being worked in is the
     * one that must not be half under another. It was already the topmost
     * panel at this point -- that is why the press is its -- so nothing
     * below changes which panel answers; only what overlaps it elsewhere. */
    {
        int const under = dbg_panel_at(ui, x, y);
        if( under >= 0 )
            dbg_z_raise_float(ui, under);
    }

    /*
     * Shift+Alt (Option) held: the WHOLE window is its drag handle. Ahead of
     * the title-bar buttons, the grip, the edges and the rows, because the
     * point of it is reaching a window whose title bar cannot be reached --
     * off the top of the surface, or under another panel -- and with the
     * modifiers down nothing on the panel is a control. A compound (a group's
     * strip and window) is picked up by its root; a docked panel is placed
     * by its dock and stays.
     *
     * A HOLLOW panel's body (the World view) is taken too, by its box
     * (dbg_panel_box_at). It fell through to the host as it does for every
     * other press, which meant the one window with the largest body was the
     * one window this could not move, and the press landed on the armed tool
     * instead (2026-11-11). Taking it here returns 1 and sets drag_panel, so
     * the host's own gates (WantsPointer) keep the world out of the drag.
     */
    if( (ui->mods & (TORIRS_CHROME_MOD_SHIFT | TORIRS_CHROME_MOD_ALT))
        == (TORIRS_CHROME_MOD_SHIFT | TORIRS_CHROME_MOD_ALT) )
    {
        int const panel = dbg_panel_box_at(ui, x, y);
        if( panel >= 0 && ui->panels[panel].style == TORIRS_CHROME_PANEL_WINDOW && !ui->panels[panel].modal )
        {
            int const root = dbg_attach_root(ui, panel);
            if( ui->panels[root].dock == TORIRS_CHROME_DOCK_NONE )
            {
                ui->drag_panel = root;
                ui->drag_grab_x = x - ui->panels[root].x;
                ui->drag_grab_y = y - ui->panels[root].y;
                ui->drag_from_x = ui->panels[root].x;
                ui->drag_from_y = ui->panels[root].y;
                ui->press = -1;
                dbg_focus_release(ui);
                return 1;
            }
        }
    }

    /*
     * A closable panel's Close, before its header drag: the button lives IN the
     * title bar, and a press on it must not also pick the window up. Acted on
     * at RELEASE like every other clickable thing here, so a press that slides
     * off cancels.
     */
    if( dbg_panel_close_at(ui, x, y) >= 0 || dbg_panel_popout_at(ui, x, y) >= 0 || dbg_panel_dock_at(ui, x, y) >= 0 )
    {
        dbg_focus_release(ui);
        ui->press = -1;
        return 1;
    }

    /* A panel's own bar, before its rows: the bar's column is inside the
     * content area, so a press there would otherwise land on whatever row it
     * happens to sit beside. */
    if( dbg_panel_scroll_press(ui, x, y) )
    {
        ui->press = -1;
        return 1;
    }

    /* The grip is tested before the widgets, not after them as the header is.
     * The header strip is empty by construction, so a control found there is a
     * control the caller deliberately put there and it should win; the grip
     * sits in the bottom-left of the content column, where the last row's
     * padding can legitimately overlap it, and a grip that loses to whatever
     * row happens to end near it is a grip that works on some panels and not
     * others. */
    {
        int const split = dbg_split_at(ui, x, y);
        int const grip = dbg_panel_grip_at(ui, x, y);

        if( split >= 0 )
        {
            ui->split_panel = split;
            ui->press = -1;
            dbg_focus_release(ui);
            return 1;
        }
        int edge_panel = -1;
        int edges = 0;

        /* The grip of a group's shown window is the compound's: its root
         * is what the resize holds (ToriRSChrome_PanelEdgeAt names the root
         * itself). */
        if( grip >= 0 && ui->panels[dbg_attach_root(ui, grip)].dock == TORIRS_CHROME_DOCK_NONE )
        {
            edge_panel = dbg_attach_root(ui, grip);
            edges = TORIRS_CHROME_EDGE_RIGHT | TORIRS_CHROME_EDGE_BOTTOM;
        }
        else if( grip < 0 )
            edges = ToriRSChrome_PanelEdgeAt(ui, x, y, &edge_panel);
        if( edges && edge_panel >= 0 )
        {
            /* The compound's outline, when the panel heads one. */
            struct ToriRSChromeRect const from = dbg_panel_extent(ui, edge_panel);
            /* The box it was taken from and where the pointer took it: each
             * moved edge then follows the pointer's TRAVEL, so the panel keeps
             * the exact point it was picked up by instead of snapping an edge
             * to the cursor on the first move. */
            ui->resize_grab_x = x - (from.x + from.w);
            ui->resize_grab_y = y - (from.y + from.h);
            ui->resize_panel = edge_panel;
            ui->resize_child = dbg_attach_child(ui, edge_panel);
            ui->resize_edges = edges;
            ui->resize_press_x = x;
            ui->resize_press_y = y;
            ui->resize_from_x = from.x;
            ui->resize_from_y = from.y;
            ui->resize_from_w = from.w;
            ui->resize_from_h = from.h;
            ui->press = -1;
            dbg_focus_release(ui);
            return 1;
        }
    }

    hit = ToriRSChrome_HitTest(ui, x, y);

    /* A press on the header with no widget under it starts a drag. Widgets win
     * -- a control that happens to sit in the title strip is still a control --
     * which is why this is tested after the hit test rather than before it. */
    if( hit < 0 )
    {
        int const header = dbg_panel_header_at(ui, x, y);
        /* The second press of a double-click on a title is the double-click,
         * not the start of another drag. */
        if( header >= 0 && dbg_title_press(ui, header, x, y) )
        {
            ui->press = -1;
            dbg_focus_release(ui);
            return 1;
        }
        /* A docked panel is placed by its dock: its header does not move it. */
        if( header >= 0 && ui->panels[header].dock == TORIRS_CHROME_DOCK_NONE )
        {
            ui->drag_panel = header;
            ui->drag_grab_x = x - ui->panels[header].x;
            ui->drag_grab_y = y - ui->panels[header].y;
            ui->drag_from_x = ui->panels[header].x;
            ui->drag_from_y = ui->panels[header].y;
            ui->press = -1;
            dbg_focus_release(ui);
            return 1;
        }
    }

    ui->press = hit;
    if( hit >= 0 && dbg_ext_mouse_down(ui, hit, x, y) )
        return 1;
    if( hit >= 0 && ui->widgets[hit].kind == TORIRS_CHROME_W_CUSTOM )
    {
        struct ToriRSChromeRect region;
        struct ToriRSChromeRect clip;

        /* The caption belongs to the row but not to the plugin surface. It
         * consumes panel input without starting a custom activation. */
        if( !ToriRSChrome_CustomRegion(ui, hit, &region, &clip) ||
            !dbg_point_in_rect(x, y, clip) )
        {
            ui->press = -1;
            dbg_focus_release(ui);
            return 1;
        }
        (void)ToriRSChrome_FocusWidget(ui, hit, 0);
        return 1;
    }
    if( hit >= 0 && ui->widgets[hit].kind == TORIRS_CHROME_W_MODELVIEW )
    {
        /* Focusable so the host can route WASD/zoom keys at it -- the same
         * focus slot text inputs use, so clicking anywhere else releases it
         * through the existing paths. */
        (void)ToriRSChrome_FocusWidget(ui, hit, 0);
        return 1;
    }
    if( hit >= 0 && ui->widgets[hit].kind == TORIRS_CHROME_W_COLORPICK )
    {
        /*
         * Two zones, and which one was pressed is the row's whole affordance:
         * the SWATCH opens the axis popup, the rest of the box is an ordinary
         * text field.
         *
         * Both, rather than one or the other, because the two ways a colour
         * arrives are different jobs. A hex out of a wiki page or another
         * client is pasted or typed; a colour chosen by eye is swept. Making
         * the row a picker alone would mean no way to enter a known value, and
         * a field alone is what this replaced.
         */
        struct ToriRSChromeWidget* w = &ui->widgets[hit];
        int const sw_x = w->x + dbg_row_box_offset(ui, w) + DBG_RULE + DBG_INPUT_PAD_X;

        if( x < sw_x + DBG_SWATCH + DBG_SWATCH_GAP / 2 )
        {
            /* Leaving the field the popup's own dismiss rule handles the
             * close, so this only ever has to open. */
            dbg_focus_release(ui);
            ToriRSChrome_ColorPickSetOpen(ui, hit, 1);
            ui->press = -1;
            return 1;
        }
        {
            /* A click drops the selection; the second click of a double one
             * selects the hex whole, as in any one-line field. */
            int const twice = dbg_field_press(ui, hit, x, y);
            dbg_select_drop(ui);
            (void)ToriRSChrome_FocusWidget(ui, hit, (int)strlen(w->text));
            if( twice )
                (void)ToriRSChrome_InputSelectAll(ui);
        }
        return 1;
    }
    if( hit >= 0 && ui->widgets[hit].kind == TORIRS_CHROME_W_TEXTAREA )
    {
        /*
         * The caret goes WHERE THE CLICK WAS, unlike a one-line field's, which
         * parks it at the end.
         *
         * Not a refinement: a multiline box holds a list long enough that the
         * user is reaching for a particular item in the middle of it, and a
         * click that always jumped to the end would make every edit start by
         * arrowing back through the whole value.
         */
        struct ToriRSChromeWidget* w = &ui->widgets[hit];
        struct ToriRSChromeRect const inner = dbg_textarea_inner(ui, dbg_textarea_box(ui, w));
        int starts[DBG_TEXTAREA_LINES_MAX];
        int lens[DBG_TEXTAREA_LINES_MAX];
        int const count = dbg_textarea_wrap(ui, w, starts, lens);
        int const line_h = dbg_textarea_line_h(ui);
        int line;

        /* The caption band is inside the row's hit box, so a press up there
         * has to land on the first VISIBLE line rather than on a negative one. */
        line = y <= inner.y ? w->scroll : w->scroll + (y - inner.y) / line_h;
        if( line >= count )
            line = count - 1;
        if( line < 0 )
            line = 0;
        /* A click puts the caret somewhere, so nothing is "all selected" any
         * more -- including the click that lands the caret where it was. A
         * double-click selects nothing here: in a box holding a list, the
         * next key would replace the lot. Ctrl+A is how that is asked for. */
        dbg_select_drop(ui);
        (void)ToriRSChrome_FocusWidget(
            ui,
            hit,
            starts[line] +
                dbg_textarea_col_at(ui, w, starts[line], lens[line], x - inner.x));
        return 1;
    }
    if( hit >= 0 && ui->widgets[hit].kind == TORIRS_CHROME_W_TEXTINPUT )
    {
        /* A click drops the selection and parks the caret at the end; the
         * second click of a double one selects the content whole, which is
         * how a field is replaced without a Backspace for every character. */
        int const twice = dbg_field_press(ui, hit, x, y);

        dbg_select_drop(ui);
        (void)ToriRSChrome_FocusWidget(
            ui, hit, (int)strlen(ui->widgets[hit].text));
        if( twice )
            (void)ToriRSChrome_InputSelectAll(ui);
    }
    else
        dbg_focus_release(ui);
    return dbg_panel_at(ui, x, y) >= 0;
}

int
ToriRSChrome_MouseUp(struct ToriRSChrome* ui, int x, int y)
{
    int hit;

    assert(ui);

    /* The release of the press that dismissed a list: the chrome's like the
     * press was, and still the chrome's until the pointer is next heard from
     * -- the host's own gates for this frame run after this returns, and a
     * tool that acts on the release must find the pointer owned. */
    if( ui->dismiss_press == 1 )
    {
        ui->dismiss_press = 2;
        ui->press = -1;
        return 1;
    }

    if( dbg_ext_mouse_up(ui, x, y) )
        return 1;

    /* The release that ends a panel's grip drag, ahead of the row logic for the
     * same reason the dropdown's is: letting go over a row must not click it. */
    if( ui->scroll_panel >= 0 )
    {
        if( dbg_valid_panel(ui, ui->scroll_panel) )
            dbg_panel_scroll_drag_to(ui, y);
        ui->scroll_panel = -1;
        ui->press = -1;
        return 1;
    }

    /* A closable panel's Close. Ahead of the row logic for the same reason
     * every other piece of panel furniture is: the button sits over the title
     * bar, not over a row. It DISCARDS -- staged rows live in the chrome and
     * nothing writes them but their own Save. */
    {
        int const panel = dbg_panel_close_at(ui, x, y);
        if( panel >= 0 && !dbg_modal_blocks(ui, x, y) )
        {
            ToriRSChrome_PanelSetVisible(ui, panel, 0);
            ui->press = -1;
            return 1;
        }
    }
    /* A poppable panel's Pop out: latched for the host, nothing hidden. */
    {
        int const panel = dbg_panel_popout_at(ui, x, y);
        if( panel >= 0 && !dbg_modal_blocks(ui, x, y) )
        {
            ui->popout_requested = panel;
            ui->press = -1;
            return 1;
        }
    }
    /* A dockable panel's Dock: latched for the host, nothing hidden. */
    {
        int const panel = dbg_panel_dock_at(ui, x, y);
        if( panel >= 0 && !dbg_modal_blocks(ui, x, y) )
        {
            ui->dock_requested = panel;
            ui->press = -1;
            return 1;
        }
    }

    /* The release that ends a bar sweep. It reports the change through the
     * ordinary activation latch -- exactly as choosing a dropdown row does --
     * so a host reacts to a colour being picked through the loop it already
     * has, and does so ONCE at the end of the sweep rather than for every
     * pixel the pointer crossed. */
    if( ui->colorpick_drag_bar != TORIRS_CHROME_COLORBAR_NONE )
    {
        int const picker = ui->colorpick_open;
        if( picker >= 0 )
            dbg_colorpick_apply_at(ui, ui->colorpick_drag_bar, x);
        ui->colorpick_drag_bar = TORIRS_CHROME_COLORBAR_NONE;
        ui->press = -1;
        if( picker >= 0 )
            ui->activated = picker;
        return 1;
    }

    /* The release that ends a grip drag. It reports consumed and returns
     * before the row logic below, so letting go of the grip over a row does
     * not also choose that row. */
    if( ui->dropdown_scroll_drag )
    {
        if( ui->dropdown_open >= 0 )
            dbg_dropdown_scroll_drag_to(ui, y);
        ui->dropdown_scroll_drag = 0;
        ui->press = -1;
        return 1;
    }

    /* The release that ends a resize, before the one that ends a drag: the two
     * are exclusive, and this one also reports consumed so the click that set
     * the width is not delivered to the world underneath. */
    if( ui->resize_panel >= 0 )
    {
        if( dbg_valid_panel(ui, ui->resize_panel) && !ui->panels[ui->resize_panel].maximised )
        {
            struct ToriRSChromePanel* p = &ui->panels[ui->resize_panel];
            int left;
            int top;
            int right;
            int bottom;
            dbg_panel_resize_edges(ui, ui->resize_panel, x, y);
            dbg_panel_snap_edges(ui, ui->resize_panel);
            /* The compound's box against the one it was taken from: the
             * root (a group's frame) is what a host lays out, so the root
             * is what records that the user sized it. */
            if( dbg_compound_box(ui, ui->resize_panel, &left, &top, &right, &bottom)
                && (right - left != ui->resize_from_w || bottom - top != ui->resize_from_h
                    || left != ui->resize_from_x || top != ui->resize_from_y) )
                p->user_placed = 1;
        }
        ui->resize_panel = -1;
        ui->resize_child = -1;
        ui->press = -1;
        return 1;
    }

    /* The release that ends a drag. It lands the panel at the cursor one last
     * time, snaps it (ToriRSChrome_SetSnap) and retires the grab -- and
     * reports consumed, so the click that dropped the panel is not also
     * delivered to whatever is underneath it. */
    if( ui->drag_panel >= 0 )
    {
        int const slop = TORIRS_CHROME_DOUBLE_CLICK_SLOP * (ui->scale > 0 ? ui->scale : 1);
        int const still = abs((x - ui->drag_grab_x) - ui->drag_from_x) <= slop
                          && abs((y - ui->drag_grab_y) - ui->drag_from_y) <= slop;

        /* Let go where it was picked up: a click on the title, not a
         * placement -- the panel stays put (no snap moves a clicked panel)
         * and the host hears of it through ToriRSChrome_TakeTitleClick. */
        if( still && dbg_valid_panel(ui, ui->drag_panel) )
            ui->title_click = ui->drag_panel;
        else if( dbg_valid_panel(ui, ui->drag_panel) && !ui->panels[ui->drag_panel].maximised )
        {
            struct ToriRSChromePanel* p = &ui->panels[ui->drag_panel];
            dbg_panel_move_to(ui, ui->drag_panel, x - ui->drag_grab_x, y - ui->drag_grab_y);
            dbg_panel_snap_drop(ui, ui->drag_panel);
            if( p->x != ui->drag_from_x || p->y != ui->drag_from_y )
                p->user_placed = 1;
        }
        ui->drag_panel = -1;
        ui->press = -1;
        return 1;
    }

    /* Every gesture that may end outside the dialog has ended above; from
     * here a release behind a modal is about nothing. */
    if( dbg_modal_blocks(ui, x, y) )
    {
        ui->press = -1;
        return 1;
    }

    if( ui->dropdown_open >= 0 )
    {
        int const row = dbg_dropdown_row_at(ui, x, y);
        if( row >= 0 )
        {
            struct ToriRSChromeWidget* dd = &ui->widgets[ui->dropdown_open];
            int const chosen = ui->dropdown_open;
            int const selected = dd->scroll + row;

            if( !dbg_option_enabled(ui, dd, selected) )
            {
                ui->press = -1;
                return 1;
            }
            dd->selected = selected;
            if( dd->structured_options )
            {
                struct ToriRSChromeSelectOption const* option =
                    dbg_structured_option(ui, dd, selected);
                dbg_copy(
                    dd->selected_value,
                    TORIRS_CHROME_SELECT_VALUE_MAX,
                    option ? option->value : "");
            }
            dbg_change_widget(ui, chosen, TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
            dbg_dropdown_close(ui);
            /* Reported like any other activation, so a caller drains choices
             * and clicks through one TakeActivated loop. */
            ui->activated = chosen;
            ui->press = -1;
            return 1;
        }
    }

    hit = ToriRSChrome_HitTest(ui, x, y);
    /* Press and release must land on the same widget, so a drag off a checkbox
     * cancels rather than toggles. */
    if( hit >= 0 && hit == ui->press )
    {
        struct ToriRSChromeWidget* w = &ui->widgets[hit];
        if( dbg_ext_click(ui, hit, x, y) )
        {
            /* An editor row: handled there. */
        }
        else if( w->kind == TORIRS_CHROME_W_CUSTOM )
        {
            struct ToriRSChromeRect region;
            struct ToriRSChromeRect clip;
            int const scale = ui->scale_q;

            if( ToriRSChrome_CustomRegion(ui, hit, &region, &clip) &&
                dbg_point_in_rect(x, y, clip) )
                (void)ToriRSChrome_CustomActivate(
                    ui, hit, ToriRSChrome_UnscalePx(scale, x - region.x),
                    ToriRSChrome_UnscalePx(scale, y - region.y));
        }
        else if( w->kind == TORIRS_CHROME_W_CHECKBOX )
        {
            w->checked = !w->checked;
            dbg_change_widget(ui, hit, TORIRS_CHROME_CHANGE_WIDGET_CHECKED);
            ui->activated = hit;
            dbg_dirty_widget(ui, hit);
        }
        else if( w->kind == TORIRS_CHROME_W_LISTROW )
        {
            /*
             * Which zone: the switch at the right end flips it, and anything
             * left of that -- the affordance and the name both -- opens the
             * row. The NAME opening it rather than doing nothing is the one
             * departure from the reference list, because a row whose largest
             * target is dead reads as broken; a row with no action falls back
             * to toggling, so no zone is ever inert.
             */
            int const tog_x = w->x + w->w - DBG_TOGGLE_W;
            /* A locked row is all action zone: there is no switch to hit, so
             * the right end of it opens the page like the rest. */
            if( w->row_locked || (w->row_action && x < tog_x) )
            {
                ui->activated = hit;
                ui->activated_action = 1;
            }
            else
            {
                w->checked = !w->checked;
                dbg_change_widget(ui, hit, TORIRS_CHROME_CHANGE_WIDGET_CHECKED);
                ui->activated = hit;
                ui->activated_action = 0;
            }
            dbg_dirty_widget(ui, hit);
        }
        else if( w->kind == TORIRS_CHROME_W_MENUITEM || w->kind == TORIRS_CHROME_W_BUTTON )
        {
            /* An unavailable button is not a button that reports nothing and
             * fires anyway: the activation is never recorded, so no caller
             * downstream can mistake the click for a command.
             * @see ToriRSChromeWidget::disabled. */
            if( !w->disabled )
                ui->activated = hit;
            /* The button repaints because its pressed state just ended. */
            if( w->kind == TORIRS_CHROME_W_BUTTON )
                dbg_dirty_widget(ui, hit);
        }
        else if( w->kind == TORIRS_CHROME_W_TABSTRIP )
        {
            int const tab = dbg_tab_at(ui, w, x, y);
            /* A click on the tab already showing is not a no-op to report: the
             * caller may be using the strip to re-run a page's build. It just
             * does not need the switch work, which PanelSetActiveTab skips on
             * its own. */
            if( tab >= 0 )
            {
                ToriRSChrome_PanelSetActiveTab(ui, w->panel, tab);
                ui->activated = hit;
            }
        }
        else if( w->kind == TORIRS_CHROME_W_DROPDOWN )
        {
            /* Toggle: a second click on the closed row shuts it again. */
            if( ui->dropdown_open == hit )
            {
                dbg_dropdown_close(ui);
            }
            else if( w->option_count > 0 )
            {
                /* A menu has no persistent value: clearing on open keeps the
                 * list from highlighting last time's command, and makes
                 * choosing the same row twice two activations. */
                if( w->menu_mode )
                {
                    w->selected = -1;
                    dbg_change_widget(ui, hit, TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
                }
                ui->dropdown_open = hit;
                ui->dropdown_hover_row = -1;
                dbg_dropdown_clamp(ui, w);
                dbg_dirty_widget(ui, hit);
            }
        }
    }
    ui->press = -1;
    return dbg_panel_at(ui, x, y) >= 0;
}


int
ToriRSChrome_MouseWheel(struct ToriRSChrome* ui, int x, int y, int delta)
{
    struct ToriRSChromeWidget* w;
    int before;

    assert(ui);
    if( dbg_modal_blocks(ui, x, y) )
        return 1;

    /* An open picker takes the wheel over its bars, stepping the axis under the
     * pointer by one. The wheel is the only way to move a 128-step lightness
     * bar one value at a time -- a bar that narrow gives each cell well under
     * a pixel, so a pointer cannot address them individually. */
    if( ui->colorpick_open >= 0 )
    {
        int const bar = dbg_colorpick_bar_at(ui, x, y);
        if( bar != TORIRS_CHROME_COLORBAR_NONE )
        {
            struct ToriRSChromeWidget* pick = &ui->widgets[ui->colorpick_open];
            /* Wheel up (positive delta) moves UP the axis, which is to the
             * right on every one of these bars. */
            int const next = dbg_colorbar_with(
                pick->selected, bar, dbg_colorbar_value(pick->selected, bar) + delta);
            if( next != pick->selected )
            {
                pick->selected = next;
                dbg_colorpick_write_text(pick);
                dbg_change_widget(
                    ui,
                    ui->colorpick_open,
                    TORIRS_CHROME_CHANGE_WIDGET_TEXT |
                        TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
                dbg_dirty_widget(ui, ui->colorpick_open);
                dbg_damage_add(ui, dbg_colorpick_rect(ui));
                ui->activated = ui->colorpick_open;
            }
            return 1;
        }
        if( dbg_point_in_rect(x, y, dbg_colorpick_rect(ui)) )
            return 1;
    }

    /*
     * No open list: the wheel belongs to the list, code view, graph or held
     * slider under the pointer (dbg_ext_wheel), and otherwise to the PANEL,
     * which scrolls if it can. Anything on a panel consumes the event either
     * way, so the camera behind the panel stays still.
     *
     * A CLOSED dropdown is not on that list (2026-11-09). It used to step its
     * selection, the desktop convention -- and the convention is wrong for a
     * control that sits in a scrolling page: the pointer rests wherever it
     * was when the page was scrolled, the page brings a dropdown under it,
     * and the next notches change that dropdown's value instead of moving
     * the page. In the map editor's Catalog that added a filter and flipped a
     * sort order nobody asked for, and it is why the wheel seemed to move a
     * panel three pixels a notch: twelve notches scrolled two lines and then
     * spent ten on a dropdown. Its value changes when its list is opened and
     * a row is chosen, never by a wheel passing over it.
     */
    if( ui->dropdown_open < 0 )
    {
        if( dbg_ext_wheel(ui, x, y, delta) )
            return 1;
        {
            int const panel = dbg_panel_at(ui, x, y);
            if( panel >= 0 )
            {
                /* Wheel down (negative delta) moves the content UP. */
                if( dbg_panel_scrolls(&ui->panels[panel]) )
                    dbg_panel_scroll_to(
                        ui, panel,
                        ui->panels[panel].scroll_y - delta * dbg_panel_wheel_step(ui, panel));
                return 1;
            }
            return 0;
        }
    }

    {
        struct ToriRSChromeRect const rect = dbg_dropdown_rect(ui);
        if( rect.w <= 0 || !dbg_point_in(x, y, rect.x, rect.y, rect.w, rect.h) )
            return dbg_panel_at(ui, x, y) >= 0;
    }

    w = &ui->widgets[ui->dropdown_open];
    before = w->scroll;
    /* Wheel down (negative delta) shows later options, as in a panel. */
    w->scroll -= delta;
    dbg_dropdown_clamp(ui, w);
    if( w->scroll != before )
    {
        /* The list is not a panel, so panel dirtying would not repaint it. */
        ui->dirty = 1;
        dbg_damage_add(ui, dbg_dropdown_rect(ui));
    }
    /* Consumed either way: a wheel over an open list must never also zoom the
     * camera behind it, including at the ends of the list. */
    return 1;
}

int
ToriRSChrome_WantsPointer(struct ToriRSChrome const* ui, int x, int y)
{
    assert(ui);
    /* A dialog is up: the whole surface is its, consumed into nothing beside
     * it. And a gesture an editor widget started owns the pointer wherever it
     * wanders. */
    if( ToriRSChrome_ModalPanel(ui) >= 0 || ui->slider_drag >= 0 || ui->graph_drag >= 0 ||
        ui->split_panel >= 0 )
        return 1;
    /* A gesture the chrome already started owns the pointer wherever it has
     * gone: a window dragged faster than the frame rate leaves the pointer
     * outside its own title bar, and a release the game sees out there is a
     * click into whatever the window was dragged across. */
    if( ui->drag_panel >= 0 || ui->resize_panel >= 0 || ui->scroll_panel >= 0 ||
        ui->press >= 0 || ui->colorpick_drag_bar != TORIRS_CHROME_COLORBAR_NONE )
        return 1;
    /* The click that dismissed an open list, from its press to the end of the
     * frame it was released on: it closed a menu and does nothing else. */
    if( ui->dismiss_press )
        return 1;
    if( ui->dropdown_open >= 0 )
    {
        struct ToriRSChromeRect const rect = dbg_dropdown_rect(ui);
        if( rect.w > 0 && dbg_point_in(x, y, rect.x, rect.y, rect.w, rect.h) )
            return 1;
    }
    if( ui->colorpick_open >= 0 && dbg_point_in_rect(x, y, dbg_colorpick_rect(ui)) )
        return 1;
    return dbg_panel_at(ui, x, y) >= 0;
}

int
ToriRSChrome_WantsWheel(struct ToriRSChrome const* ui, int x, int y)
{
    return ToriRSChrome_WantsPointer(ui, x, y);
}

int
ToriRSChrome_KeyChar(struct ToriRSChrome* ui, int ch)
{
    struct ToriRSChromeWidget* w;
    int len;

    assert(ui);
    if( ui->focus < 0 )
        return 0;
    if( dbg_ext_key_char(ui, ch) )
        return 1;
    /* A custom well owns focus after it is clicked. Key actions are an
     * optional extension of the panel API, but until one is declared they are
     * still consumed here: falling through would move/chat in the game behind
     * focused plugin chrome. */
    if( ui->widgets[ui->focus].kind == TORIRS_CHROME_W_CUSTOM )
        return 1;
    /* Typing edits TEXT FIELDS only -- a text input, a multiline field, or a
     * colour picker's hex. A model view holds focus so the HOST can route its
     * own keys at it; characters falling through into its unused text field
     * would be silent state nobody can see. */
    if( ui->widgets[ui->focus].kind != TORIRS_CHROME_W_TEXTINPUT &&
        ui->widgets[ui->focus].kind != TORIRS_CHROME_W_TEXTAREA &&
        ui->widgets[ui->focus].kind != TORIRS_CHROME_W_COLORPICK )
        return 0;
    /* Still no control bytes, a multiline field included: a newline arrives as
     * TORIRS_CHROME_KEY_ENTER, which is where the decision to insert one or to
     * commit belongs. A '\n' typed as a CHARACTER is a paste or a stray
     * keymap, and letting it through would put a line break in a one-line
     * field that has no way to show it. */
    if( ch < 0x20 || ch > 0x7E )
        return 0;
    w = &ui->widgets[ui->focus];
    /* Typed over a selection: the character replaces the content. */
    (void)dbg_select_erase(ui, w);
    len = (int)strlen(w->text);
    if( len >= TORIRS_CHROME_INPUT_MAX - 1 )
        return 1;
    if( w->caret < 0 )
        w->caret = 0;
    if( w->caret > len )
        w->caret = len;
    memmove(w->text + w->caret + 1, w->text + w->caret, (size_t)(len - w->caret) + 1);
    w->text[w->caret] = (char)ch;
    w->caret++;
    if( w->kind == TORIRS_CHROME_W_TEXTAREA )
        dbg_textarea_scroll_to_caret(ui, w);
    dbg_change_widget_layout(
        ui,
        ui->focus,
        TORIRS_CHROME_CHANGE_WIDGET_TEXT |
            (w->kind == TORIRS_CHROME_W_TEXTAREA
                 ? TORIRS_CHROME_CHANGE_WIDGET_SELECTED
                 : 0));
    dbg_dirty_widget(ui, ui->focus);
    return 1;
}

/**
 * The four editing keys a MULTILINE field answers differently from a one-line
 * one. @return 1 when it was one of them and it has been handled.
 *
 * Split out rather than folded into the switch below because the difference is
 * not a special case of the same behaviour: Home means the start of the LINE
 * where a one-line field has only a value to go to the start of, Up and Down
 * mean nothing at all without lines to move between, and Enter INSERTS instead
 * of committing -- which is the one that makes the control usable, since a
 * multiline field with no way to type a line break is a wide one-line field.
 */
static int
dbg_textarea_key(struct ToriRSChrome* ui, struct ToriRSChromeWidget* w, int key, int len)
{
    int starts[DBG_TEXTAREA_LINES_MAX];
    int lens[DBG_TEXTAREA_LINES_MAX];
    int count;
    int line;

    switch( key )
    {
    case TORIRS_CHROME_KEY_HOME:
    case TORIRS_CHROME_KEY_END:
    case TORIRS_CHROME_KEY_UP:
    case TORIRS_CHROME_KEY_DOWN:
        break;
    case TORIRS_CHROME_KEY_ENTER:
        /* The value has room or it does not; either way the key was ours, so
         * Enter never falls through to the commit a one-line field does. */
        if( len < TORIRS_CHROME_INPUT_MAX - 1 )
        {
            memmove(
                w->text + w->caret + 1, w->text + w->caret,
                (size_t)(len - w->caret) + 1);
            w->text[w->caret] = '\n';
            w->caret++;
            dbg_textarea_scroll_to_caret(ui, w);
            dbg_change_widget_layout(
                ui,
                ui->focus,
                TORIRS_CHROME_CHANGE_WIDGET_TEXT |
                    TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
            dbg_dirty_widget(ui, ui->focus);
        }
        return 1;
    default:
        return 0;
    }

    count = dbg_textarea_wrap(ui, w, starts, lens);
    line = dbg_textarea_line_of(starts, lens, count, w->caret);
    if( key == TORIRS_CHROME_KEY_HOME )
        w->caret = starts[line];
    else if( key == TORIRS_CHROME_KEY_END )
        w->caret = starts[line] + lens[line];
    else
    {
        int const target = line + (key == TORIRS_CHROME_KEY_UP ? -1 : 1);
        int col;

        /* Off the top or the bottom is a no-op that still CONSUMES the key:
         * letting it through would step the game's own camera the moment a
         * caret reached the first line of a field the user is typing in. */
        if( target < 0 || target >= count )
            return 1;
        col = w->caret - starts[line];
        if( col > lens[target] )
            col = lens[target];
        w->caret = starts[target] + col;
    }
    dbg_textarea_scroll_to_caret(ui, w);
    dbg_change_widget(ui, ui->focus, TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
    dbg_dirty_widget(ui, ui->focus);
    return 1;
}

int
ToriRSChrome_KeyEdit(struct ToriRSChrome* ui, int key)
{
    struct ToriRSChromeWidget* w;
    int len;
    int area;
    int text_changed = 0;

    assert(ui);
    /* Escape closes the popup that is up -- the open list of a dropdown or a
     * menu, the colour popup -- and that is all it does: the popup floats over
     * everything, so it is what the key is about whatever holds the focus,
     * and a host that sees the key consumed leaves its own Escape (deselect,
     * close the panel) for the next press. Nothing handled it before
     * 2026-11-09: with no field focused the key was not the chrome's, and the
     * editor's hotkeys are off while a list is open, so the File menu stayed
     * up until something was clicked. */
    if( key == TORIRS_CHROME_KEY_ESCAPE && (ui->dropdown_open >= 0 || ui->colorpick_open >= 0) )
    {
        if( ui->dropdown_open >= 0 )
            dbg_dropdown_close(ui);
        if( ui->colorpick_open >= 0 )
            ToriRSChrome_ColorPickSetOpen(ui, ui->colorpick_open, 0);
        return 1;
    }
    /* Escape closes the dialog -- unless a field in it has the keyboard, which
     * takes the first Escape for itself. */
    if( key == TORIRS_CHROME_KEY_ESCAPE )
    {
        int const modal = ToriRSChrome_ModalPanel(ui);
        int const typing =
            ui->focus >= 0 && (ui->widgets[ui->focus].kind == TORIRS_CHROME_W_TEXTINPUT ||
                               ui->widgets[ui->focus].kind == TORIRS_CHROME_W_TEXTAREA ||
                               ui->widgets[ui->focus].kind == TORIRS_CHROME_W_COLORPICK ||
                               ui->widgets[ui->focus].kind == TORIRS_CHROME_W_CODE);
        if( modal >= 0 && !typing )
        {
            dbg_focus_release(ui);
            ToriRSChrome_PanelSetVisible(ui, modal, 0);
            return 1;
        }
    }
    if( ui->focus < 0 )
        return 0;
    if( dbg_ext_key_edit(ui, key) )
        return 1;
    if( ui->widgets[ui->focus].kind == TORIRS_CHROME_W_CUSTOM )
    {
        if( key == TORIRS_CHROME_KEY_ESCAPE )
            (void)ToriRSChrome_FocusWidget(ui, -1, 0);
        return 1;
    }
    /* Same rule as KeyChar: editing keys belong to text fields alone. */
    if( ui->widgets[ui->focus].kind != TORIRS_CHROME_W_TEXTINPUT &&
        ui->widgets[ui->focus].kind != TORIRS_CHROME_W_TEXTAREA &&
        ui->widgets[ui->focus].kind != TORIRS_CHROME_W_COLORPICK )
        return 0;
    w = &ui->widgets[ui->focus];
    area = w->kind == TORIRS_CHROME_W_TEXTAREA;
    /* With the content all selected, Backspace and Delete clear it -- the
     * whole of what they are for there -- and any other key drops the
     * selection and then does what it always does from the caret, which
     * selecting put at the end. */
    if( ui->select_all )
    {
        if( key == TORIRS_CHROME_KEY_BACKSPACE || key == TORIRS_CHROME_KEY_DELETE )
        {
            int const had = w->text[0] != '\0';
            (void)dbg_select_erase(ui, w);
            if( had )
                dbg_input_changed(ui, w);
            else
                dbg_dirty_widget_paint(ui, ui->focus);
            return 1;
        }
        dbg_select_drop(ui);
    }
    len = (int)strlen(w->text);
    if( w->caret < 0 )
        w->caret = 0;
    if( w->caret > len )
        w->caret = len;

    if( area && dbg_textarea_key(ui, w, key, len) )
        return 1;

    switch( key )
    {
    case TORIRS_CHROME_KEY_BACKSPACE:
        if( w->caret > 0 )
        {
            memmove(w->text + w->caret - 1, w->text + w->caret, (size_t)(len - w->caret) + 1);
            w->caret--;
            text_changed = 1;
            break;
        }
        return 1;
    case TORIRS_CHROME_KEY_DELETE:
        if( w->caret < len )
        {
            memmove(w->text + w->caret, w->text + w->caret + 1, (size_t)(len - w->caret));
            text_changed = 1;
            break;
        }
        return 1;
    case TORIRS_CHROME_KEY_LEFT:
        if( w->caret > 0 )
        {
            w->caret--;
            break;
        }
        return 1;
    case TORIRS_CHROME_KEY_RIGHT:
        if( w->caret < len )
        {
            w->caret++;
            break;
        }
        return 1;
    case TORIRS_CHROME_KEY_HOME:
        if( w->caret != 0 )
        {
            w->caret = 0;
            break;
        }
        return 1;
    case TORIRS_CHROME_KEY_END:
        if( w->caret != len )
        {
            w->caret = len;
            break;
        }
        return 1;
    case TORIRS_CHROME_KEY_ENTER:
        /* Enter COMMITS, which for a colour is where the typed hex becomes a
         * palette entry and the swatch catches up. A multiline field never
         * reaches this -- see dbg_textarea_key, where Enter inserts. */
        if( w->kind == TORIRS_CHROME_W_COLORPICK )
            ToriRSChrome_ColorPickCommitText(ui, ui->focus);
        ui->activated = ui->focus;
        return 1;
    case TORIRS_CHROME_KEY_ESCAPE:
        /* Escape ABANDONS: the field goes back to the value it is showing
         * rather than committing the half-typed hex the way a blur does. That
         * is the one difference between the two ways out of an edit, and it is
         * the difference the key is for. */
        if( w->kind == TORIRS_CHROME_W_COLORPICK )
        {
            dbg_colorpick_write_text(w);
            dbg_change_widget(ui, ui->focus, TORIRS_CHROME_CHANGE_WIDGET_TEXT);
        }
        dbg_change_widget(ui, ui->focus, TORIRS_CHROME_CHANGE_WIDGET_FOCUS);
        dbg_dirty_widget(ui, ui->focus);
        ui->focus = -1;
        return 1;
    default:
        return 0;
    }

    /* The tail every key that MOVED or ERASED something shares. A multiline
     * field has to follow its caret; a one-line one scrolls at the draw. */
    if( area )
        dbg_textarea_scroll_to_caret(ui, w);
    if( text_changed )
        dbg_change_widget_layout(
            ui,
            ui->focus,
            TORIRS_CHROME_CHANGE_WIDGET_TEXT |
                (area ? TORIRS_CHROME_CHANGE_WIDGET_SELECTED : 0));
    else if( area )
        dbg_change_widget(ui, ui->focus, TORIRS_CHROME_CHANGE_WIDGET_SELECTED);
    dbg_dirty_widget(ui, ui->focus);
    return 1;
}

int
ToriRSChrome_TakeActivated(struct ToriRSChrome* ui)
{
    int const fired = ui ? ui->activated : -1;
    if( ui )
    {
        /* Carried across the drain, because a caller can only ask which kind
         * of activation it got AFTER it has taken one. */
        ui->taken_action = ui->activated_action;
        ui->taken_expand = ui->activated_expand;
        ui->activated_expand = 0;
        ui->taken_custom =
            ui->activated_custom && dbg_valid_widget(ui, fired) &&
            ui->widgets[fired].kind == TORIRS_CHROME_W_CUSTOM;
        ui->taken_menu = ui->taken_custom && ui->activated_menu;
        ui->taken_x = ui->activated_x;
        ui->taken_y = ui->activated_y;
        ui->taken_selection_generation = ui->activated_selection_generation;
        ui->taken_widget_serial = ui->activated_widget_serial;
        ui->activated = -1;
        ui->activated_action = 0;
        ui->activated_custom = 0;
        ui->activated_menu = 0;
    }
    return fired;
}

int
ToriRSChrome_ActivationWasMenu(struct ToriRSChrome const* ui)
{
    assert(ui);
    return ui->taken_menu;
}

int
ToriRSChrome_ActivationWasAction(struct ToriRSChrome const* ui)
{
    assert(ui);
    return ui->taken_action;
}

int
ToriRSChrome_ActivationWasCustom(
    struct ToriRSChrome const* ui,
    int* out_x,
    int* out_y,
    uint32_t* out_selection_generation,
    uint32_t* out_widget_serial)
{
    assert(ui);
    if( out_x )
        *out_x = ui->taken_x;
    if( out_y )
        *out_y = ui->taken_y;
    if( out_selection_generation )
        *out_selection_generation = ui->taken_selection_generation;
    if( out_widget_serial )
        *out_widget_serial = ui->taken_widget_serial;
    return ui->taken_custom;
}

/* The map editor's widgets: this file's second half. @see the forward
 * declarations at the top. */
#include "uitree_debug_overlay_widgets.u.c"
/* Gesture frames into the widgets above (workbench 6.1). */
#include "uitree_debug_overlay_gesture.u.c"
