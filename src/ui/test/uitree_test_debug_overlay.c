/*
 * ToriRSChrome model tests: the parts a BMP cannot check.
 *
 * The visual tests (ui/test/uitree_debug_overlay_visual.c, `make -C src
 * test-debug-overlay-visual`) cover what the overlay *looks* like. These cover
 * what it *promises*: that measurement matches the baked font, that a clean
 * frame does no work, that damage is the union of old and new bounds, that
 * input edits the model the way a single-line edit control does, and that the
 * menu geometry inlined into uitree_debug_overlay.c still equals
 * UIMinimenu_LayoutFromLineBox.
 */
#include "test_harness.h"

#include "torirs_chrome_metrics.h"
#include "uitree_debug_font_metrics.h"
#include "uitree_debug_overlay.h"

/* One live model for the whole file; ~60 KB is well past a sane stack frame. */
static struct ToriRSChrome g_ui;

/*
 * The duplication guard. uitree_debug_overlay.c recomputes
 * UIMinimenu_LayoutFromLineBox rather than including uitree_minimenu.h, because
 * including it would give a no-dependency module a dependency on all of ui/.
 * This test is allowed to include both, so the copy cannot drift unnoticed.
 *
 * It checks the derived quantities the overlay actually uses — panel height,
 * row baselines and the hit box — against the reference layout, for every line
 * box either font could ever have.
 */
static void
test_debug_overlay_menu_geometry(void)
{
    for( int box = 8; box <= 24; box++ )
    {
        struct UIMinimenuLayout const l = UIMinimenu_LayoutFromLineBox(box);
        TEST_ASSERT(l.line_height == box - 2, "minimenu line_height formula");
        TEST_ASSERT(l.row_stride == box - 1, "minimenu row_stride formula");
        TEST_ASSERT(l.header_bar_h == box, "minimenu header_bar_h formula");
        TEST_ASSERT(l.separator_y == box + 2, "minimenu separator_y formula");
        TEST_ASSERT(l.option_base_y == 2 * box - 1, "minimenu option_base_y formula");
        TEST_ASSERT(l.chrome_h == box + 5, "minimenu chrome_h formula");
        TEST_ASSERT(l.hover_above == box - 3, "minimenu hover_above formula");
        TEST_ASSERT(l.hover_below == 3, "minimenu hover_below formula");
        TEST_ASSERT(l.width_pad == 8, "minimenu width_pad is the reference allowance");
        TEST_ASSERT(l.border_inset == box + 3, "minimenu border_inset formula");
    }

    /* The overlay's own menu panel, measured against the reference formulas at
     * the menu font's real line box. */
    {
        struct UIMinimenuLayout const l =
            UIMinimenu_LayoutFromLineBox(ToriRSChromeFont_Menu_LINE_BOX);
        int panel;
        int rows[3];
        struct ToriRSChromeRect rect;

        ToriRSChrome_Init(&g_ui);
        panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_MENU, 40, 60, 0, "Choose Option");
        rows[0] = ToriRSChrome_MenuItem(&g_ui, panel, "Walk here");
        rows[1] = ToriRSChrome_MenuItem(&g_ui, panel, "Examine Guard");
        rows[2] = ToriRSChrome_MenuItem(&g_ui, panel, "Cancel");
        TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "menu panel builds");

        rect = ToriRSChrome_PanelRect(&g_ui, panel);
        TEST_ASSERT(rect.h == 3 * l.row_stride + l.chrome_h, "menu height == UIMinimenu_Height");
        TEST_ASSERT(
            rect.w ==
                ToriRSChrome_MeasureText(TORIRS_CHROME_FONT_MENU, 1, "Examine Guard") + l.width_pad,
            "menu width == widest row + width_pad");

        for( int i = 0; i < 3; i++ )
        {
            /* The overlay reads top-to-bottom, so row i is the reference's row
             * i counted from the top: UIMinimenu_OptionY with the reverse
             * already undone. */
            int const baseline = rect.y + i * l.row_stride + l.option_base_y;
            TEST_ASSERT(
                g_ui.widgets[rows[i]].y == baseline - l.hover_above, "menu row hit box top");
            TEST_ASSERT(
                g_ui.widgets[rows[i]].h == l.hover_above + l.hover_below,
                "menu row hit box height");
        }

        /* A click inside a row's band picks that row. The reference band is the
         * open interval (y - hover_above, y + hover_below), which is
         * hover_above + hover_below == box tall while rows are only
         * row_stride == box - 1 apart: consecutive bands overlap by one pixel,
         * and UIMinimenu_HitOption returns the FIRST match, so the seam belongs
         * to the upper row. The overlay's half-open boxes plus first-match
         * iteration reproduce that exactly — asserted here so the two never
         * drift apart on the seam. */
        {
            int const mid = rect.y + 1 * l.row_stride + l.option_base_y;
            TEST_ASSERT(
                ToriRSChrome_HitTest(&g_ui, rect.x + 4, mid) == rows[1], "menu hit picks row");
            TEST_ASSERT(
                ToriRSChrome_HitTest(&g_ui, rect.x + 4, mid - l.hover_above) == rows[0],
                "menu band seam goes to the row above");
            TEST_ASSERT(
                ToriRSChrome_HitTest(&g_ui, rect.x + 4, mid - l.hover_above + 1) == rows[1],
                "menu hit band top edge");
            TEST_ASSERT(
                ToriRSChrome_HitTest(&g_ui, rect.x + 4, mid + l.hover_below) != rows[1],
                "menu hit band stops below");
        }
    }
}

/* Measurement is the module's one piece of borrowed knowledge: it sums the
 * baked advance table. If that ever stops matching the table the fonts were
 * baked from, every panel is the wrong width. */
static void
test_debug_overlay_measure(void)
{
    static char const* const cases[] = {
        "", "i", "W", "Choose Option", "fps 60  tris 128394", "||  ", "0123456789",
    };

    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        int small = 0;
        int menu = 0;
        for( unsigned char const* p = (unsigned char const*)cases[i]; *p; p++ )
        {
            small += ToriRSChromeFont_Small_advance_px[*p];
            menu += ToriRSChromeFont_Menu_advance_px[*p];
        }
        TEST_ASSERT(
            ToriRSChrome_MeasureText(TORIRS_CHROME_FONT_SMALL, 1, cases[i]) == small,
            "measure small");
        TEST_ASSERT(
            ToriRSChrome_MeasureText(TORIRS_CHROME_FONT_MENU, 1, cases[i]) == menu, "measure menu");
    }

    TEST_ASSERT(
        ToriRSChrome_FontLineHeight(TORIRS_CHROME_FONT_SMALL, 1) ==
            ToriRSChromeFont_Small_LINE_HEIGHT,
        "small ascent");
    TEST_ASSERT(
        ToriRSChrome_FontLineBox(TORIRS_CHROME_FONT_MENU, 1) == ToriRSChromeFont_Menu_LINE_BOX,
        "menu line box");
    /* A wider face has to measure wider, or the two tables got swapped. */
    TEST_ASSERT(
        ToriRSChrome_MeasureText(TORIRS_CHROME_FONT_MENU, 1, "Choose Option") >
            ToriRSChrome_MeasureText(TORIRS_CHROME_FONT_SMALL, 1, "Choose Option"),
        "menu face is the wider one");
}

/*
 * The scaled-chrome claim: 2x and 3x are the 1x chrome multiplied, exactly.
 *
 * Worth pinning rather than assuming, because it is a property of the BAKE and
 * not of this module -- fontbake scales every glyph and every metric by the
 * same integer, and if it ever stopped doing so (a rounded advance, a glyph
 * resampled instead of block-scaled) the chrome would still lay out and still
 * draw, just fractionally wrong at one size and not the other. Which is
 * precisely the bug nobody finds by looking.
 */
static void
test_debug_overlay_scaled_metrics(void)
{
    static char const* const cases[] = {
        "", "i", "W", "Choose Option", "fps 60  tris 128394", "0123456789",
    };
    static int const slots[] = { TORIRS_CHROME_FONT_SMALL,
                                 TORIRS_CHROME_FONT_BODY,
                                 TORIRS_CHROME_FONT_MENU };

    for( int si = 0; si < 3; si++ )
    {
        int const slot = slots[si];
        for( int scale = TORIRS_CHROME_SCALE_MIN; scale <= TORIRS_CHROME_SCALE_MAX; scale++ )
        {
            TEST_ASSERT(
                ToriRSChrome_FontLineHeight(slot, scale) ==
                    ToriRSChrome_FontLineHeight(slot, 1) * scale,
                "scaled ascent is the 1x ascent times the scale");
            TEST_ASSERT(
                ToriRSChrome_FontLineBox(slot, scale) ==
                    ToriRSChrome_FontLineBox(slot, 1) * scale,
                "scaled line box is the 1x line box times the scale");
            for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
                TEST_ASSERT(
                    ToriRSChrome_MeasureText(slot, scale, cases[i]) ==
                        ToriRSChrome_MeasureText(slot, 1, cases[i]) * scale,
                    "scaled measure is the 1x measure times the scale");
        }
    }
}

/*
 * And the same claim one level up: a scaled PANEL is the 1x panel multiplied.
 *
 * The metrics test above proves the fonts scale; this proves the layout does,
 * which is the half that lives in this file. Row padding, rules, the header
 * block and the content column all have to move together -- a padding that
 * stayed at 1x while the text grew is a panel whose rows overlap, and it is
 * invisible until someone runs the editor on a HighDPI display.
 */
static void
test_debug_overlay_scaled_layout(void)
{
    struct ToriRSChromeRect base = { 0, 0, 0, 0 };

    for( int scale = TORIRS_CHROME_SCALE_MIN; scale <= TORIRS_CHROME_SCALE_MAX; scale++ )
    {
        struct ToriRSChromeRect rect;
        int panel;

        ToriRSChrome_Init(&g_ui);
        ToriRSChrome_SetScale(&g_ui, scale);
        panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 0, "Map Editor");
        ToriRSChrome_Label(&g_ui, panel, "a considerably longer row");
        ToriRSChrome_Checkbox(&g_ui, panel, "block", 1);
        ToriRSChrome_TextInput(&g_ui, panel, "Height", "30");
        ToriRSChrome_Build(&g_ui);
        rect = ToriRSChrome_PanelRect(&g_ui, panel);

        TEST_ASSERT(ToriRSChrome_Scale(&g_ui) == scale, "scale is what was set");
        if( scale == 1 )
            base = rect;
        else
        {
            TEST_ASSERT(rect.w == base.w * scale, "panel width scales exactly");
            TEST_ASSERT(rect.h == base.h * scale, "panel height scales exactly");
        }
    }
    ToriRSChrome_Init(&g_ui);
}

/* The retained-mode claim: a frame where nothing changed rebuilds nothing. */
static void
test_debug_overlay_retained(void)
{
    int panel;
    int label;
    int prim_count = 0;
    int first_count;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 0, "Debug");
    label = ToriRSChrome_Label(&g_ui, panel, "fps 60");

    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "first build rebuilds");
    ToriRSChrome_Prims(&g_ui, &first_count);
    TEST_ASSERT(first_count > 0, "first build produced prims");

    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 0, "clean frame does not rebuild");
    ToriRSChrome_Prims(&g_ui, &prim_count);
    TEST_ASSERT(prim_count == first_count, "clean frame keeps the display list");

    /* Same value written again is not a change. This is what stops an app that
     * pushes its frame counter every frame from relaying out every frame. */
    ToriRSChrome_SetText(&g_ui, label, "fps 60");
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 0, "identical SetText does not dirty");

    ToriRSChrome_SetText(&g_ui, label, "fps 59");
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "changed SetText dirties");

    ToriRSChrome_SetChecked(&g_ui, label, 0);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 0, "no-op SetChecked does not dirty");

    /* A hover that lands nowhere must not dirty either — mouse motion over an
     * empty screen is the most common event there is. */
    ToriRSChrome_MouseMove(&g_ui, 900, 900);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 0, "hover miss does not dirty");
}

/* Damage is old ∪ new: the pixels a moved or shrunk panel vacated are invalid
 * too, which is the whole reason the union exists. */
static void
test_debug_overlay_damage(void)
{
    int panel;
    struct ToriRSChromeRect d;
    struct ToriRSChromeRect before;
    struct ToriRSChromeRect after;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 100, 100, 0, "Stats");
    ToriRSChrome_Label(&g_ui, panel, "tris 128394");
    ToriRSChrome_Build(&g_ui);

    before = ToriRSChrome_PanelRect(&g_ui, panel);
    TEST_ASSERT(ToriRSChrome_Damage(&g_ui, &d), "first build damages");
    TEST_ASSERT(
        d.x == before.x && d.y == before.y && d.w == before.w && d.h == before.h,
        "first damage is the panel");

    ToriRSChrome_DamageClear(&g_ui);
    TEST_ASSERT(!ToriRSChrome_Damage(&g_ui, &d), "cleared damage is empty");

    ToriRSChrome_PanelMove(&g_ui, panel, 140, 130);
    ToriRSChrome_Build(&g_ui);
    after = ToriRSChrome_PanelRect(&g_ui, panel);
    TEST_ASSERT(ToriRSChrome_Damage(&g_ui, &d), "move damages");
    TEST_ASSERT(d.x == before.x && d.y == before.y, "damage starts at the old top-left");
    TEST_ASSERT(
        d.x + d.w == after.x + after.w && d.y + d.h == after.y + after.h,
        "damage ends at the new bottom-right");

    /* Hiding a panel damages what it used to cover, and nothing else. */
    ToriRSChrome_DamageClear(&g_ui);
    ToriRSChrome_PanelSetVisible(&g_ui, panel, 0);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(ToriRSChrome_Damage(&g_ui, &d), "hide damages");
    TEST_ASSERT(
        d.x == after.x && d.y == after.y && d.w == after.w && d.h == after.h,
        "hide damage is the vacated rect");
    {
        int n = -1;
        ToriRSChrome_Prims(&g_ui, &n);
        TEST_ASSERT(n == 0, "a hidden panel emits nothing");
    }

    /* Two dirty panels union into one box, the way a WM_PAINT invalid region
     * accumulates before the paint. */
    {
        int a;
        int b;
        ToriRSChrome_Init(&g_ui);
        a = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 40, "A");
        b = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 300, 200, 40, "B");
        ToriRSChrome_Label(&g_ui, a, "a");
        ToriRSChrome_Label(&g_ui, b, "b");
        ToriRSChrome_Build(&g_ui);
        TEST_ASSERT(ToriRSChrome_Damage(&g_ui, &d), "two panels damage");
        TEST_ASSERT(d.x == 0 && d.y == 0, "union covers the first panel");
        TEST_ASSERT(d.x + d.w >= 340 && d.y + d.h >= 200, "union covers the second panel");
    }

    /* A fixed-pane readout is a paint mutation, not a layout mutation. Its
     * exact row bubbles dirty to the panel while an unrelated sibling subtree
     * remains clean. */
    {
        int fixed;
        int sibling;
        int readout;
        struct ToriRSChromeRect row;

        ToriRSChrome_Init(&g_ui);
        fixed = ToriRSChrome_PanelAdd(
            &g_ui, TORIRS_CHROME_PANEL_WINDOW, 20, 30, 220, "Page");
        readout = ToriRSChrome_Label(&g_ui, fixed, "status: idle");
        sibling = ToriRSChrome_PanelAdd(
            &g_ui, TORIRS_CHROME_PANEL_WINDOW, 400, 40, 180, "Other");
        ToriRSChrome_Label(&g_ui, sibling, "untouched");
        ToriRSChrome_Build(&g_ui);
        ToriRSChrome_DamageClear(&g_ui);
        row.x = g_ui.widgets[readout].x;
        row.y = g_ui.widgets[readout].y;
        row.w = g_ui.widgets[readout].w;
        row.h = g_ui.widgets[readout].h;

        ToriRSChrome_SetText(&g_ui, readout, "status: ready");
        TEST_ASSERT(
            g_ui.panels[fixed].dirty && g_ui.panels[fixed].paint_only_dirty &&
                !g_ui.panels[sibling].dirty,
            "one readout dirties only its containing subtree for paint");
        ToriRSChrome_Build(&g_ui);
        TEST_ASSERT(ToriRSChrome_Damage(&g_ui, &d), "the changed readout has damage");
        TEST_ASSERT(
            d.x == row.x && d.y == row.y && d.w == row.w && d.h == row.h,
            "a fixed readout damages its row instead of the whole pane");
    }
}

/*
 * A window panel wears the minimenu's chrome: body fill, black header bar, the
 * separator under it, a bottom rule and a rail down each side -- at the same
 * offsets dbg_build_menu uses, because a panel and a real game menu on screen
 * together have to read as one widget.
 *
 * The outer 1px outline this used to draw is deliberately gone: the minimenu
 * has no such edge, and it was the one thing that still gave a panel away.
 */
static void
test_debug_overlay_border(void)
{
    struct UIMinimenuLayout const l = UIMinimenu_LayoutFromLineBox(ToriRSChromeFont_Menu_LINE_BOX);
    int panel;
    struct ToriRSChromePrim const* prims;
    int count = 0;
    int outlines = 0;
    int fills = 0;
    int header = 0;
    int separator = 0;
    int bottom = 0;
    int rails = 0;
    struct ToriRSChromeRect rect;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 20, 20, 120, "Border");
    ToriRSChrome_Label(&g_ui, panel, "body");
    ToriRSChrome_Build(&g_ui);
    rect = ToriRSChrome_PanelRect(&g_ui, panel);
    TEST_ASSERT(rect.w == 120, "fixed_w wins over content width");

    prims = ToriRSChrome_Prims(&g_ui, &count);
    for( int i = 0; i < count; i++ )
    {
        struct ToriRSChromePrim const* q = &prims[i];
        if( q->kind != TORIRS_CHROME_PRIM_RECT )
            continue;
        if( q->x == rect.x && q->y == rect.y && q->w == rect.w && q->h == rect.h )
        {
            if( q->filled )
                fills++;
            else
                outlines++;
        }
        if( q->x == rect.x + 1 && q->y == rect.y + 1 && q->w == rect.w - 2 &&
            q->h == l.header_bar_h )
            header++;
        if( q->x == rect.x + 1 && q->y == rect.y + l.separator_y && q->w == rect.w - 2 &&
            q->h == 1 )
            separator++;
        if( q->x == rect.x + 1 && q->y == rect.y + rect.h - 2 && q->w == rect.w - 2 && q->h == 1 )
            bottom++;
        if( q->y == rect.y + l.separator_y && q->w == 1 && q->h == rect.h - l.border_inset &&
            (q->x == rect.x + 1 || q->x == rect.x + rect.w - 2) )
            rails++;
    }
    TEST_ASSERT(fills == 1, "panel body is one filled rect");
    TEST_ASSERT(outlines == 0, "no outer outline: the minimenu does not draw one");
    TEST_ASSERT(header == 1, "header bar at the minimenu's offset");
    TEST_ASSERT(separator == 1, "separator rule at the minimenu's offset");
    TEST_ASSERT(bottom == 1, "bottom rule at the minimenu's offset");
    TEST_ASSERT(rails == 2, "a rail down each side, starting at the separator");

    /* Chrome after body, or the fill paints over the chrome it belongs to. */
    {
        int body_at = -1;
        int chrome_at = -1;
        for( int i = 0; i < count; i++ )
        {
            struct ToriRSChromePrim const* q = &prims[i];
            if( q->kind != TORIRS_CHROME_PRIM_RECT )
                continue;
            if( body_at < 0 && q->x == rect.x && q->y == rect.y && q->w == rect.w &&
                q->h == rect.h )
                body_at = i;
            if( chrome_at < 0 && q->x == rect.x + 1 && q->y == rect.y + 1 &&
                q->w == rect.w - 2 && q->h == l.header_bar_h )
                chrome_at = i;
        }
        TEST_ASSERT(body_at >= 0 && chrome_at > body_at, "chrome draws after the body");
    }

    /* Row content is clipped to the content column, so an over-long label is
     * cut at the border instead of painting across it. */
    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT )
            continue;
        TEST_ASSERT(prims[i].clip.x >= rect.x, "text clip inside the panel");
        TEST_ASSERT(
            prims[i].clip.x + prims[i].clip.w <= rect.x + rect.w, "text clip stops at the border");
    }
}

/*
 * A select's value is ELIDED to its strip, and therefore always centred.
 *
 * Photographed defect: the Feature Flags page showed "Revision default (Mouse
 * whe", "(Normal (60" and "(Reference" -- four of six values sliced mid-word
 * with the chevron sitting on the cut, and no ellipsis. The strip was measured
 * to the arrow and the value was never cut to it, so the clip did the cutting.
 *
 * The other half is what made it read as two faults: the draw centred a value
 * that fit and LEFT-ALIGNED one that did not, so the same page had two values
 * centred and four hard against the left edge. Elision removes the second
 * case, so the centring assertion below is the one that says the column is a
 * column.
 *
 * MUTATION: drop the `dbg_elide_text` call in dbg_push_dropdown_button and
 * both halves go red -- the string runs past its own clip, and it stops being
 * centred.
 */
static void
test_debug_overlay_select_elides(void)
{
    /* Long enough that no panel this presents into could hold it: the point
     * is the value that does not fit, and one that did would test nothing. */
    static char const* const OPTIONS[] = {
        "Revision default (Mouse wheel, inverted, with acceleration)",
        "Off",
    };
    int const scale = 1;
    int panel;
    int drop;
    int arrow_x;
    int strip_x;
    int strip_w;
    int shown_w;
    int left_gap;
    int right_gap;
    int found = 0;
    int count = 0;
    struct ToriRSChromePrim const* prims;
    struct ToriRSChromeWidget const* box;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 220, "Camera");
    /* UNLABELLED, so the value strip is the whole row and the assertions below
     * need no opinion about the caption column or about stacking. */
    drop = ToriRSChrome_Dropdown(&g_ui, panel, "", OPTIONS, 2, 0);
    TEST_ASSERT(drop >= 0, "the select was created");
    ToriRSChrome_Build(&g_ui);

    box = &g_ui.widgets[drop];
    arrow_x = box->x + box->w - TORIRS_CHROME_M_FIELD_INSET * scale -
              TORIRS_CHROME_M_DROP_ARROW * scale;
    strip_x = box->x + TORIRS_CHROME_M_FIELD_INSET * scale;
    strip_w = arrow_x - strip_x;
    TEST_ASSERT(strip_w > 0, "the value strip has room to be judged");
    TEST_ASSERT(
        ToriRSChrome_MeasureText(g_ui.theme.font_row, scale, OPTIONS[0]) > strip_w,
        "the fixture's value really is too long for its strip");

    prims = ToriRSChrome_Prims(&g_ui, &count);
    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT )
            continue;
        if( prims[i].y < box->y || prims[i].y > box->y + box->h )
            continue;
        found++;
        shown_w = ToriRSChrome_MeasureText(g_ui.theme.font_row, scale, prims[i].text);

        /* The cut is MARKED. A value that merely stopped would read as a
         * rendering fault; three dots say "there is more of this name". */
        TEST_ASSERT(
            strlen(prims[i].text) >= 3 &&
                strcmp(prims[i].text + strlen(prims[i].text) - 3, "...") == 0,
            "an over-long select value ends in an ellipsis");
        TEST_ASSERT(
            strncmp(prims[i].text, OPTIONS[0], strlen(prims[i].text) - 3) == 0,
            "and what is shown is a PREFIX of the value, not some other string");

        /* No glyph is sliced: the whole of what is drawn fits left of the
         * arrow. Measured against the strip, not against the clip -- a clip
         * that cuts is exactly the defect. */
        TEST_ASSERT(prims[i].x >= strip_x, "the value starts inside its strip");
        TEST_ASSERT(prims[i].x + shown_w <= arrow_x, "and ends before the arrow");

        /* Centred, because after elision there is no other case. */
        left_gap = prims[i].x - strip_x;
        right_gap = arrow_x - (prims[i].x + shown_w);
        TEST_ASSERT(
            left_gap - right_gap <= 1 && right_gap - left_gap <= 1,
            "an elided value is centred in its strip like every other value");
    }
    TEST_ASSERT(found == 1, "the closed select drew exactly one value string");
    ToriRSChrome_Init(&g_ui);
}

/*
 * An explanatory LABEL row WRAPS, and owns the height it wraps to.
 *
 * Photographed defect: Client Settings drew "Scaling draws the whole canvas
 * larger, the 3D scene" and then nothing -- the rest of the sentence did not
 * exist, on both lanes, with empty panel underneath it. A label row was one
 * `dbg_push_text` and exactly one DBG_ROW_H of height, so anything wider than
 * the panel was cut at the border mid-word.
 *
 * The assertion that matters is not "it is more than one line": it is that
 * the lines CONCATENATE BACK to the sentence, so nothing was dropped between
 * them, and that the row after it starts below the last of them.
 *
 * MUTATION: make dbg_label_wrap_w return 0, or put DBG_ROW_H back in
 * dbg_widget_height's PLAIN case, and the reassembly is short / the next row
 * overlaps.
 */
static void
test_debug_overlay_label_wraps(void)
{
    static char const SENTENCE[] =
        "Scaling draws the whole canvas larger, the 3D scene included, and "
        "the filter decides how the enlarged pixels are resolved.";
    int panel;
    int label;
    int below;
    int content_w;
    int count = 0;
    int lines = 0;
    size_t at = 0;
    char rebuilt[sizeof(SENTENCE) + 8];
    struct ToriRSChromePrim const* prims;
    struct ToriRSChromeWidget const* row;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 220, "Client");
    label = ToriRSChrome_Label(&g_ui, panel, SENTENCE);
    below = ToriRSChrome_Checkbox(&g_ui, panel, "Fullscreen", 0);
    TEST_ASSERT(label >= 0 && below >= 0, "the fixture rows were created");
    ToriRSChrome_Build(&g_ui);

    row = &g_ui.widgets[label];
    content_w = row->w;
    TEST_ASSERT(
        ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, SENTENCE) > content_w,
        "the fixture's sentence really is wider than the row it is in");
    TEST_ASSERT(
        row->h > TORIRS_CHROME_M_ROW_H,
        "a sentence that does not fit one line is given more than one line of row");
    TEST_ASSERT(
        row->h % TORIRS_CHROME_M_ROW_H == 0,
        "and the row is a whole number of lines tall");

    rebuilt[0] = '\0';
    prims = ToriRSChrome_Prims(&g_ui, &count);
    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT )
            continue;
        if( prims[i].y <= row->y || prims[i].y > row->y + row->h )
            continue;
        lines++;
        TEST_ASSERT(
            ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, prims[i].text) <= content_w,
            "no wrapped line is wider than the column it was wrapped to");
        TEST_ASSERT(
            at + strlen(prims[i].text) < sizeof(rebuilt), "the reassembly buffer holds");
        memcpy(rebuilt + at, prims[i].text, strlen(prims[i].text));
        at += strlen(prims[i].text);
        rebuilt[at] = '\0';
    }
    TEST_ASSERT(lines > 1, "the sentence was drawn as more than one line");
    TEST_ASSERT(
        row->h == lines * TORIRS_CHROME_M_ROW_H,
        "the row reserves exactly the lines it drew -- no gap, no overlap");
    TEST_ASSERT(
        strcmp(rebuilt, SENTENCE) == 0,
        "the drawn lines concatenate back to the whole sentence: none of it was cut");

    /* And the row under it starts BELOW the last line, which is the half a
     * height that lied about itself would break. */
    TEST_ASSERT(
        g_ui.widgets[below].y >= row->y + row->h,
        "the next row starts under the last wrapped line");
    ToriRSChrome_Init(&g_ui);
}

/*
 * A KEY/VALUE row whose value cannot share the key's line STACKS: the key on
 * its line, the value wrapped right-aligned on the rows below, and the row
 * owns that height. One that fits stays one line.
 *
 * Photographed defect (Android 12 emulator, 2026-12-03): Client Settings drew
 * "Telemetry cost" and "0.0 us/f, 0 hooks, 0 ev/min, 0 B/min" over each other
 * -- the value right-aligned, the key left-aligned, one line, no rule for a
 * value wider than what the key leaves.
 *
 * MUTATION: make dbg_key_value_wrap_w return 0 and the value's first glyphs
 * land on the key's line, left of the key's end; drop the height check from
 * ToriRSChrome_SetText and the grown row overlaps the checkbox under it.
 */
static void
test_debug_overlay_key_value_stacks(void)
{
    static char const KEY[] = "Telemetry cost";
    static char const VALUE[] = "12.3 us/f, 41 hooks, 3 ev/min, 1.2 KB/min";
    int panel;
    int long_row;
    int short_row;
    int below;
    int count = 0;
    int key_right = -1;
    int key_y = -1;
    int lines = 0;
    size_t at = 0;
    char rebuilt[sizeof(VALUE) + 8];
    struct ToriRSChromePrim const* prims;
    struct ToriRSChromeWidget const* row;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 220, "Client");
    long_row = ToriRSChrome_KeyValue(&g_ui, panel, KEY, VALUE);
    short_row = ToriRSChrome_KeyValue(&g_ui, panel, "Region", "12850");
    below = ToriRSChrome_Checkbox(&g_ui, panel, "Fullscreen", 0);
    TEST_ASSERT(long_row >= 0 && short_row >= 0 && below >= 0, "the fixture rows were created");
    ToriRSChrome_Build(&g_ui);

    row = &g_ui.widgets[long_row];
    TEST_ASSERT(
        ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, KEY) +
                ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, VALUE) >
            row->w,
        "the fixture's key and value really do not fit one line");
    TEST_ASSERT(row->h > TORIRS_CHROME_M_DATA_ROW_H, "the row that cannot fit is taller than one line");
    TEST_ASSERT(
        g_ui.widgets[short_row].h == TORIRS_CHROME_M_DATA_ROW_H, "a row that fits keeps its one line");

    rebuilt[0] = '\0';
    prims = ToriRSChrome_Prims(&g_ui, &count);
    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT || strcmp(prims[i].text, KEY) != 0 )
            continue;
        if( prims[i].y <= row->y || prims[i].y > row->y + row->h )
            continue;
        key_right = prims[i].x + ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, KEY);
        key_y = prims[i].y;
    }
    TEST_ASSERT(key_right >= 0, "the key was drawn in its row");
    for( int i = 0; i < count; i++ )
    {
        int line_w;
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT || strcmp(prims[i].text, KEY) == 0 )
            continue;
        if( prims[i].y <= row->y || prims[i].y > row->y + row->h )
            continue;
        lines++;
        line_w = ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, prims[i].text);
        TEST_ASSERT(prims[i].y > key_y || prims[i].x >= key_right, "no value line covers the key");
        TEST_ASSERT(prims[i].x + line_w <= row->x + row->w, "no value line runs out of its row");
        TEST_ASSERT(at + strlen(prims[i].text) < sizeof(rebuilt), "the reassembly buffer holds");
        memcpy(rebuilt + at, prims[i].text, strlen(prims[i].text));
        at += strlen(prims[i].text);
        rebuilt[at] = '\0';
    }
    TEST_ASSERT(lines >= 1, "the value was drawn");
    TEST_ASSERT(
        row->h == TORIRS_CHROME_M_DATA_ROW_H + lines * TORIRS_CHROME_M_ROW_H,
        "the row reserves the key's line and exactly the value lines it drew");
    TEST_ASSERT(strcmp(rebuilt, VALUE) == 0, "the value lines concatenate back to the value: none of it was cut");
    TEST_ASSERT(
        g_ui.widgets[short_row].y >= row->y + row->h, "the next row starts under the stacked value");

    /* A value that changes length re-lays the page, not only its paint: the
     * short row grown long pushes the checkbox down. */
    ToriRSChrome_SetText(&g_ui, short_row, VALUE);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.widgets[short_row].h > TORIRS_CHROME_M_DATA_ROW_H, "a value grown past its line stacks");
    TEST_ASSERT(
        g_ui.widgets[below].y >= g_ui.widgets[short_row].y + g_ui.widgets[short_row].h,
        "and the row under it moves down instead of being drawn over");
    ToriRSChrome_SetText(&g_ui, short_row, "12850");
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(
        g_ui.widgets[short_row].h == TORIRS_CHROME_M_DATA_ROW_H, "and one shrunk back fits its line again");
    ToriRSChrome_Init(&g_ui);
}

/* Checkbox: hit box, press/release pairing, toggle, activation latch. */
static void
test_debug_overlay_checkbox(void)
{
    int panel;
    int box;
    int cx;
    int cy;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 30, 30, 0, "Toggles");
    box = ToriRSChrome_Checkbox(&g_ui, panel, "wireframe", 0);
    ToriRSChrome_Build(&g_ui);

    cx = g_ui.widgets[box].x + 2;
    cy = g_ui.widgets[box].y + 2;
    TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, cx, cy) == box, "checkbox hit");
    TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, cx, cy - 40) != box, "miss above the row");

    TEST_ASSERT(ToriRSChrome_MouseDown(&g_ui, cx, cy) == 1, "press over a panel is consumed");
    ToriRSChrome_MouseUp(&g_ui, cx, cy);
    TEST_ASSERT(ToriRSChrome_Checked(&g_ui, box) == 1, "click toggles on");
    TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == box, "toggle latches activation");
    TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == -1, "activation drains once");
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "toggle dirtied the panel");

    /* Press here, release elsewhere: a cancelled click, not a toggle. */
    ToriRSChrome_MouseDown(&g_ui, cx, cy);
    ToriRSChrome_MouseUp(&g_ui, 900, 900);
    TEST_ASSERT(ToriRSChrome_Checked(&g_ui, box) == 1, "drag-off does not toggle");
    TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == -1, "drag-off does not activate");

    /* Hover changes the row's colour, so it has to dirty — and only once. */
    ToriRSChrome_Build(&g_ui);
    ToriRSChrome_MouseMove(&g_ui, cx, cy);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "hover enter dirties");
    ToriRSChrome_MouseMove(&g_ui, cx + 1, cy + 1);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 0, "hover within the same row does not dirty");
    ToriRSChrome_MouseMove(&g_ui, 900, 900);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "hover leave dirties");

    /* Clicks land outside every panel: not consumed, so the app can pass them
     * on to the game's own hit test. */
    TEST_ASSERT(ToriRSChrome_MouseDown(&g_ui, 900, 900) == 0, "press off-panel is not consumed");
}

/* Text input: focus, insertion at the caret, the editing keys, and the bounds
 * that keep a fixed buffer safe. */
static void
test_debug_overlay_textinput(void)
{
    int panel;
    int input;
    int box;
    int cx;
    int cy;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 8, 8, 0, "Console");
    input = ToriRSChrome_TextInput(&g_ui, panel, "cmd", "ab");
    box = ToriRSChrome_Checkbox(&g_ui, panel, "echo", 0);
    ToriRSChrome_Build(&g_ui);

    cx = g_ui.widgets[input].x + g_ui.widgets[input].w - 4;
    cy = g_ui.widgets[input].y + 2;

    TEST_ASSERT(!ToriRSChrome_KeyChar(&g_ui, 'x'), "typing without focus is ignored");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, input), "ab") == 0, "unfocused text unchanged");

    ToriRSChrome_MouseDown(&g_ui, cx, cy);
    TEST_ASSERT(g_ui.focus == input, "click focuses the input");
    TEST_ASSERT(g_ui.widgets[input].caret == 2, "focus puts the caret at the end");

    TEST_ASSERT(ToriRSChrome_KeyChar(&g_ui, 'c'), "typing consumed");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, input), "abc") == 0, "append at the caret");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_LEFT);
    ToriRSChrome_KeyChar(&g_ui, 'X');
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, input), "abXc") == 0, "insert mid-string");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_BACKSPACE);
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, input), "abc") == 0, "backspace deletes left");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_HOME);
    TEST_ASSERT(g_ui.widgets[input].caret == 0, "home");
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_DELETE);
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, input), "bc") == 0, "delete removes right");
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_BACKSPACE);
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, input), "bc") == 0, "backspace at 0 is a no-op");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_END);
    TEST_ASSERT(g_ui.widgets[input].caret == 2, "end");
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_RIGHT);
    TEST_ASSERT(g_ui.widgets[input].caret == 2, "right at the end is a no-op");

    TEST_ASSERT(!ToriRSChrome_KeyChar(&g_ui, '\n'), "control bytes are not inserted");
    TEST_ASSERT(!ToriRSChrome_KeyChar(&g_ui, 0x1B), "escape byte is not inserted");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, input), "bc") == 0, "text survives control bytes");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_ENTER);
    TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == input, "enter commits");

    /* The buffer is fixed; typing past it must stop, not run off the end. */
    for( int i = 0; i < TORIRS_CHROME_INPUT_MAX * 2; i++ )
        ToriRSChrome_KeyChar(&g_ui, 'z');
    TEST_ASSERT(
        (int)strlen(ToriRSChrome_Text(&g_ui, input)) == TORIRS_CHROME_INPUT_MAX - 1,
        "input is bounded");

    /* Clicking a non-input widget drops focus, so keys stop being swallowed. */
    ToriRSChrome_MouseDown(&g_ui, g_ui.widgets[box].x + 2, g_ui.widgets[box].y + 2);
    TEST_ASSERT(g_ui.focus == -1, "clicking a checkbox unfocuses the input");
    ToriRSChrome_MouseUp(&g_ui, g_ui.widgets[box].x + 2, g_ui.widgets[box].y + 2);

    /* Escape releases focus too. */
    ToriRSChrome_MouseDown(&g_ui, cx, cy);
    TEST_ASSERT(g_ui.focus == input, "refocus");
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_ESCAPE);
    TEST_ASSERT(g_ui.focus == -1, "escape releases focus");

    /* The caret blink repaints, but only while something is focused. */
    ToriRSChrome_Build(&g_ui);
    ToriRSChrome_SetCaretVisible(&g_ui, 0);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 0, "blink with no focus does not repaint");
    ToriRSChrome_MouseDown(&g_ui, cx, cy);
    ToriRSChrome_Build(&g_ui);
    ToriRSChrome_SetCaretVisible(&g_ui, 1);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "blink with focus repaints");
}


/*
 * The multiline field: wrapping, the four keys that differ from a one-line
 * field's, the caret a click places, and the box that follows it.
 *
 * WHY THE WRAP IS TESTED FROM THE OUTSIDE. ToriRSChrome_WrapText is public
 * because more than one presentation breaks the same string for the same box
 * and they have to agree; a wrap that only the draw could see
 * would let them drift with nothing failing.
 */
static void
test_debug_overlay_textarea(void)
{
    int panel;
    int area;
    int one;
    int starts[8];
    int lens[8];
    int n;
    int line_h;

    /* ---- the wrap, on its own ---- */
    n = ToriRSChrome_WrapText(TORIRS_CHROME_FONT_SMALL, 1, "", 100, starts, lens, 8);
    TEST_ASSERT(n == 1 && lens[0] == 0, "an empty value is one empty line");

    n = ToriRSChrome_WrapText(TORIRS_CHROME_FONT_SMALL, 1, "a\nb", 1000, starts, lens, 8);
    TEST_ASSERT(n == 2, "a hard newline breaks a line");
    TEST_ASSERT(starts[0] == 0 && lens[0] == 1, "and is not part of the line before it");
    TEST_ASSERT(starts[1] == 2 && lens[1] == 1, "nor of the one after");

    n = ToriRSChrome_WrapText(TORIRS_CHROME_FONT_SMALL, 1, "a\n", 1000, starts, lens, 8);
    TEST_ASSERT(n == 2 && lens[1] == 0, "a trailing newline still opens a line");

    /* Narrow enough that "aaa bbb" cannot be one line: the break goes after the
     * space, so the slices stay contiguous and a caret offset is still on
     * exactly one of them. */
    {
        int const w = ToriRSChrome_MeasureText(TORIRS_CHROME_FONT_SMALL, 1, "aaa b");
        n = ToriRSChrome_WrapText(TORIRS_CHROME_FONT_SMALL, 1, "aaa bbb", w, starts, lens, 8);
        TEST_ASSERT(n == 2, "a line too long for the box wraps");
        TEST_ASSERT(starts[1] == starts[0] + lens[0], "wrapped slices are contiguous");
        TEST_ASSERT(lens[0] == 4, "the break goes after the space, not through the word");
    }

    /* A single word wider than the box has nowhere to break BETWEEN words, and
     * must break inside it rather than loop or run off the edge. */
    {
        int const w = ToriRSChrome_MeasureText(TORIRS_CHROME_FONT_SMALL, 1, "aa");
        n = ToriRSChrome_WrapText(TORIRS_CHROME_FONT_SMALL, 1, "aaaaaa", w, starts, lens, 8);
        TEST_ASSERT(n > 1, "an unbreakable word still wraps");
        TEST_ASSERT(lens[0] > 0, "and every line consumes at least one byte");
    }

    /* ---- the widget ---- */
    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 8, 8, 0, "Ground Items");
    area = ToriRSChrome_TextArea(&g_ui, panel, "Highlighted items", "ab", 3);
    one = ToriRSChrome_TextInput(&g_ui, panel, "cmd", "");
    ToriRSChrome_Build(&g_ui);
    line_h = ToriRSChrome_FontLineBox(g_ui.theme.font_row, g_ui.scale);

    TEST_ASSERT(
        g_ui.widgets[area].h > g_ui.widgets[one].h,
        "a multiline row is taller than a one-line one");
    TEST_ASSERT(
        g_ui.widgets[area].h == TORIRS_CHROME_M_ROW_H + 3 * line_h +
                                    2 * TORIRS_CHROME_M_TEXTAREA_PAD_Y + 2,
        "and exactly its caption band plus its own three lines");

    /* A click inside the box focuses it and puts the caret WHERE IT LANDED --
     * the one thing a one-line field does differently, because a list long
     * enough to need this control is one the user is reaching into. */
    ToriRSChrome_MouseDown(
        &g_ui, g_ui.widgets[area].x + 2, g_ui.widgets[area].y + TORIRS_CHROME_M_ROW_H + 4);
    TEST_ASSERT(g_ui.focus == area, "click focuses the box");
    TEST_ASSERT(g_ui.widgets[area].caret == 0, "a click at the left edge lands at column 0");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_END);
    TEST_ASSERT(g_ui.widgets[area].caret == 2, "end goes to the end of the LINE");

    /* Enter INSERTS. A one-line field commits on it, and a multiline field that
     * did the same would have no way to type a second line at all. */
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_ENTER);
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, area), "ab\n") == 0, "enter inserts a newline");
    TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == -1, "and does not commit");

    ToriRSChrome_KeyChar(&g_ui, 'c');
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, area), "ab\nc") == 0, "typing on the new line");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_HOME);
    TEST_ASSERT(g_ui.widgets[area].caret == 3, "home goes to the start of the LINE");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_UP);
    TEST_ASSERT(g_ui.widgets[area].caret == 0, "up moves a line, keeping the column");
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_UP);
    TEST_ASSERT(g_ui.widgets[area].caret == 0, "up from the first line is a no-op");
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_DOWN);
    TEST_ASSERT(g_ui.widgets[area].caret == 3, "down moves back");

    /* A column past the end of the target line clamps to it rather than
     * landing in the middle of the line after. */
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_END);
    ToriRSChrome_SetText(&g_ui, area, "abcdef\ng");
    g_ui.widgets[area].caret = 6;
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_DOWN);
    TEST_ASSERT(g_ui.widgets[area].caret == 8, "a short line clamps the column");

    /* The box follows the caret: more lines than it shows scrolls it, and a
     * value that shrinks scrolls it back rather than leaving it past the end. */
    ToriRSChrome_SetText(&g_ui, area, "1\n2\n3\n4\n5");
    g_ui.widgets[area].caret = (int)strlen(ToriRSChrome_Text(&g_ui, area));
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_END);
    TEST_ASSERT(g_ui.widgets[area].scroll == 2, "the last line of five is in a three-line box");
    ToriRSChrome_SetText(&g_ui, area, "1");
    TEST_ASSERT(g_ui.widgets[area].scroll == 0, "a shorter value scrolls back into view");

    /* Up and down mean nothing to a one-line field, and must not be swallowed
     * there -- the host has other uses for an arrow key. */
    ToriRSChrome_MouseDown(&g_ui, g_ui.widgets[one].x + 2, g_ui.widgets[one].y + 2);
    TEST_ASSERT(g_ui.focus == one, "focus the one-line field");
    TEST_ASSERT(
        !ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_UP),
        "a one-line field does not consume up");
}

/* Layout: rows stack in insertion order, the panel sizes to its widest row, and
 * text baselines sit where ToriDraw2D_DrawString's `y -= line_height` puts them. */
static void
test_debug_overlay_layout(void)
{
    int panel;
    int a;
    int b;
    struct ToriRSChromeRect rect;
    struct ToriRSChromePrim const* prims;
    int count = 0;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 0, NULL);
    a = ToriRSChrome_Label(&g_ui, panel, "short");
    ToriRSChrome_Separator(&g_ui, panel);
    b = ToriRSChrome_Label(&g_ui, panel, "a considerably longer row");
    ToriRSChrome_Build(&g_ui);

    rect = ToriRSChrome_PanelRect(&g_ui, panel);
    TEST_ASSERT(g_ui.widgets[a].y < g_ui.widgets[b].y, "rows stack downward in order");
    TEST_ASSERT(
        rect.w >= ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, "a considerably longer row"),
        "panel fits its widest row");
    TEST_ASSERT(
        g_ui.widgets[b].y + g_ui.widgets[b].h <= rect.y + rect.h, "last row fits inside the panel");
    /* No title given, so no title bar and no menu-face text. Asserted against
     * the MENU face rather than for the row face: which face rows use is the
     * theme's choice (ToriRSChromeTheme::font_row), and the claim here is only that
     * the bold title face went unused. */
    prims = ToriRSChrome_Prims(&g_ui, &count);
    for( int i = 0; i < count; i++ )
        TEST_ASSERT(
            prims[i].kind != TORIRS_CHROME_PRIM_TEXT ||
                prims[i].font_slot != TORIRS_CHROME_FONT_MENU,
            "untitled window panel draws no menu-face text");

    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT )
            continue;
        TEST_ASSERT(prims[i].baseline == 1, "overlay text is baseline-positioned");
        /* The glyph line box is [y - line_height, y - line_height + line_box).
         * Both edges have to be inside the panel or the row is misplaced. */
        TEST_ASSERT(
            prims[i].y - ToriRSChrome_FontLineHeight(prims[i].font_slot, 1) >= rect.y,
            "glyph box top inside the panel");
        TEST_ASSERT(
            prims[i].y - ToriRSChrome_FontLineHeight(prims[i].font_slot, 1) +
                    ToriRSChrome_FontLineBox(prims[i].font_slot, 1) <=
                rect.y + rect.h,
            "glyph box bottom inside the panel");
    }
}

/* Capacity: the model is fixed-size, so over-filling has to report rather than
 * scribble. `overflow` is the honest signal that the display list is short. */
static void
test_debug_overlay_capacity(void)
{
    int panel;

    ToriRSChrome_Init(&g_ui);
    for( int i = 0; i < TORIRS_CHROME_MAX_PANELS; i++ )
        TEST_ASSERT(ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 20, "p") >= 0,
                    "panels up to the cap");
    TEST_ASSERT(
        ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 20, "p") == -1,
        "one panel past the cap fails");
    TEST_ASSERT(g_ui.overflow == 1, "panel overflow is reported");

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 20, "p");
    for( int i = 0; i < TORIRS_CHROME_MAX_WIDGETS; i++ )
        TEST_ASSERT(ToriRSChrome_Label(&g_ui, panel, "x") >= 0, "widgets up to the cap");
    TEST_ASSERT(ToriRSChrome_Label(&g_ui, panel, "x") == -1, "one widget past the cap fails");

    /* Over-long strings truncate into the fixed buffers, terminator included. */
    ToriRSChrome_Init(&g_ui);
    {
        static char long_text[TORIRS_CHROME_INPUT_MAX * 3];
        int w;
        memset(long_text, 'A', sizeof(long_text) - 1);
        long_text[sizeof(long_text) - 1] = '\0';
        panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 0, long_text);
        w = ToriRSChrome_Label(&g_ui, panel, long_text);
        TEST_ASSERT((int)strlen(ToriRSChrome_Text(&g_ui, w)) == TORIRS_CHROME_INPUT_MAX - 1,
                    "label text truncates");
        TEST_ASSERT((int)strlen(g_ui.panels[panel].title) == TORIRS_CHROME_LABEL_MAX - 1,
                    "panel title truncates");
    }

    /* Every entry point has to survive a bad handle: a debug overlay that
     * crashes the client it is meant to debug is worse than none. */
    ToriRSChrome_Init(&g_ui);
    ToriRSChrome_SetText(&g_ui, 99, "x");
    ToriRSChrome_SetLabel(&g_ui, -1, "x");
    ToriRSChrome_SetChecked(&g_ui, 99, 1);
    ToriRSChrome_SetColor(&g_ui, -5, 0xFFFFFF);
    ToriRSChrome_PanelMove(&g_ui, 99, 0, 0);
    ToriRSChrome_PanelSetVisible(&g_ui, -1, 1);
    TEST_ASSERT(ToriRSChrome_Checked(&g_ui, 99) == 0, "Checked on a bad handle is 0");
    TEST_ASSERT(ToriRSChrome_Text(&g_ui, 99)[0] == '\0', "Text on a bad handle is empty");
    TEST_ASSERT(ToriRSChrome_PanelRect(&g_ui, 99).w == 0, "PanelRect on a bad handle is empty");
    TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, 0, 0) == -1, "hit test on an empty model");
    TEST_ASSERT(ToriRSChrome_Label(&g_ui, 99, "x") == -1, "widget on a bad panel fails");

    /* Reset clears the model but leaves the vacated pixels marked. */
    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 50, 50, 60, "gone");
    ToriRSChrome_Label(&g_ui, panel, "x");
    ToriRSChrome_Build(&g_ui);
    ToriRSChrome_DamageClear(&g_ui);
    ToriRSChrome_Reset(&g_ui);
    {
        struct ToriRSChromeRect d;
        int n = -1;
        TEST_ASSERT(ToriRSChrome_Damage(&g_ui, &d), "reset damages the old bounds");
        TEST_ASSERT(d.x == 50 && d.y == 50, "reset damage is where the panel was");
        ToriRSChrome_Build(&g_ui);
        ToriRSChrome_Prims(&g_ui, &n);
        TEST_ASSERT(n == 0, "reset empties the display list");
        TEST_ASSERT(g_ui.panel_count == 0 && g_ui.widget_count == 0, "reset empties the model");
    }
}

/*
 * The emit pass. Two things matter and neither is visible in a BMP: the whole
 * display list travels as ONE desc holding a pointer (so a steady overlay costs
 * a pointer copy, not N desc copies), and that desc is emitted LAST, so
 * developer chrome is over everything the walk drew.
 */
static void
test_debug_overlay_emit_pass(void)
{
    struct UITree* tree;
    struct UITreeHost host;
    struct TestHostState state;
    struct UITreeEmitBuffer buf;
    struct UITreeNodeSpec spec;
    int panel;
    int overlay_descs = 0;
    int last_is_overlay = 0;
    int prim_count = 0;

    tree = UITree_New(8);
    UITree_TestHostInit(&host, &state);
    UITree_EmitBufferInit(&buf);

    /* Something ordinary for the walk to emit, then the overlay node last —
     * the position a RevConfig root layout normally gives it. */
    UITree_TestPushXy(tree, -1, UIELEM_RS_RECT, 500, 0, 0, 50, 50);
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_BUILTIN_DEBUG_OVERLAY;
    spec.component_id = 501;
    spec.u.debug_overlay.font_id_small = 494;
    spec.u.debug_overlay.font_id_menu = 496;
    TEST_ASSERT(UITree_Push(tree, -1, &spec) >= 0, "overlay node pushes");
    UITree_TestResolve(tree);

    /* No overlay on the host: the pass costs one request and emits nothing. */
    UITree_EmitWalk(tree, &host, &buf, -1);
    for( int i = 0; i < buf.count; i++ )
        TEST_ASSERT(buf.cmds[i].kind != UITREE_EMIT_DEBUG_OVERLAY, "no overlay, no desc");

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 4, 4, 0, "Debug");
    ToriRSChrome_Checkbox(&g_ui, panel, "wireframe", 1);
    ToriRSChrome_Label(&g_ui, panel, "fps 60");
    ToriRSChrome_Build(&g_ui);
    ToriRSChrome_Prims(&g_ui, &prim_count);
    state.debug_overlay = &g_ui;

    buf.count = 0;
    UITree_EmitWalk(tree, &host, &buf, -1);
    for( int i = 0; i < buf.count; i++ )
    {
        if( buf.cmds[i].kind != UITREE_EMIT_DEBUG_OVERLAY )
            continue;
        overlay_descs++;
        last_is_overlay = (i == buf.count - 1);
        TEST_ASSERT(buf.cmds[i].debug_prim_count == prim_count, "desc carries the prim count");
        TEST_ASSERT(
            buf.cmds[i].debug_prims == ToriRSChrome_Prims(&g_ui, NULL),
            "desc carries the host's list by pointer, not a copy");
        TEST_ASSERT(buf.cmds[i].component_id == 501, "desc carries the node's component id");
        TEST_ASSERT(
            buf.cmds[i].debug_faces->font_id[TORIRS_CHROME_FONT_SMALL] == 494 &&
                buf.cmds[i].debug_faces->font_id[TORIRS_CHROME_FONT_MENU] == 496,
            "desc carries the slot -> scene font mapping");
    }
    TEST_ASSERT(overlay_descs == 1, "the whole display list is one desc");
    TEST_ASSERT(last_is_overlay, "the overlay desc is emitted last");
    TEST_ASSERT(buf.count > 1, "the ordinary walk still emitted");

    UITree_EmitBufferFree(&buf);
    UITree_Free(tree);
}

/* Hidden widgets: no space, no hit box, and the handle survives. */
static void
test_debug_overlay_hidden(void)
{
    struct ToriRSChromeRect full;
    struct ToriRSChromeRect less;
    int panel;
    int a;
    int b;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 0, "T");
    a = ToriRSChrome_Label(&g_ui, panel, "row a");
    b = ToriRSChrome_Checkbox(&g_ui, panel, "row b", 0);
    ToriRSChrome_Build(&g_ui);
    full = ToriRSChrome_PanelRect(&g_ui, panel);

    ToriRSChrome_SetHidden(&g_ui, b, 1);
    ToriRSChrome_Build(&g_ui);
    less = ToriRSChrome_PanelRect(&g_ui, panel);
    TEST_ASSERT(less.h < full.h, "hiding a row shrinks the panel");
    TEST_ASSERT(g_ui.widgets[b].w == 0 && g_ui.widgets[b].h == 0, "hidden row has no box");

    ToriRSChrome_SetHidden(&g_ui, b, 0);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(ToriRSChrome_PanelRect(&g_ui, panel).h == full.h, "unhiding restores the layout");
    (void)a;
}

/* Table layout: labelled controls share one box column; off, they don't. */
static void
test_debug_overlay_table(void)
{
    int panel;
    int a;
    int b;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 0, "T");
    a = ToriRSChrome_TextInput(&g_ui, panel, "X", "one");
    b = ToriRSChrome_TextInput(&g_ui, panel, "Longer label", "two");

    /* The observable is each input's CONTENT text prim -- its x is the box
     * start plus a fixed pad, and "one"/"two" are unique strings. Matching
     * fills by input_bg colour is the trap this replaces: in the osrs theme
     * that black is also the chrome's black, so the filter caught rails and
     * header bars and compared their x instead. */
    {
        int one_x = -1;
        int two_x = -1;
        int count;
        struct ToriRSChromePrim const* prims;

        ToriRSChrome_Build(&g_ui);
        prims = ToriRSChrome_Prims(&g_ui, &count);
        for( int i = 0; i < count; i++ )
        {
            if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT || !prims[i].text )
                continue;
            if( strcmp(prims[i].text, "one") == 0 )
                one_x = prims[i].x;
            if( strcmp(prims[i].text, "two") == 0 )
                two_x = prims[i].x;
        }
        TEST_ASSERT(one_x >= 0 && two_x >= 0, "both input contents drew");
        /*
         * ONE column, always -- "X" and "Longer label" put their boxes at the
         * same x.
         *
         * This used to be opt-in (PanelSetTable) and off by default, so a box
         * started right after its own label and a panel of rows read as a
         * ragged pile. Worse, the column moved whenever a label's text
         * changed, which slid every field in the panel sideways under the
         * cursor. It is now the only behaviour, and it is what the CS2
         * executor lays out too -- see TORIRS_CHROME_M_LABEL_W.
         */
        TEST_ASSERT(one_x == two_x, "every labelled box shares one column");
    }

    /*
     * An UNLABELLED row gets no column: there is nothing to line it up with,
     * and holding 104 pixels open for a caption that is never drawn is how a
     * lone control in a narrow panel ends up half the panel's width.
     */
    {
        int bare;
        int bare_x = -1;
        int labelled_x = -1;
        int count;
        struct ToriRSChromePrim const* prims;

        bare = ToriRSChrome_TextInput(&g_ui, panel, "", "three");
        ToriRSChrome_Build(&g_ui);
        prims = ToriRSChrome_Prims(&g_ui, &count);
        for( int i = 0; i < count; i++ )
        {
            if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT || !prims[i].text )
                continue;
            if( strcmp(prims[i].text, "three") == 0 )
                bare_x = prims[i].x;
            if( strcmp(prims[i].text, "one") == 0 )
                labelled_x = prims[i].x;
        }
        TEST_ASSERT(bare_x >= 0 && labelled_x >= 0, "both contents drew");
        TEST_ASSERT(bare_x < labelled_x, "an unlabelled row reserves no label column");
        (void)bare;
    }
    (void)a;
    (void)b;
}

/*
 * Removal, and the free list under it.
 *
 * The property that matters is not "the slot comes back" but that nothing keeps
 * pointing at a widget that is gone: a stale `focus` or `hover` is a click
 * delivered to whatever gets recycled into the hole.
 */
static void
test_debug_overlay_remove(void)
{
    int panel;
    int a;
    int b;
    int c;
    int reused;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 0, "P");
    a = ToriRSChrome_Label(&g_ui, panel, "a");
    b = ToriRSChrome_Checkbox(&g_ui, panel, "b", 0);
    c = ToriRSChrome_Label(&g_ui, panel, "c");
    ToriRSChrome_Build(&g_ui);

    /* Latch the middle row, then remove it out from under the latches. */
    g_ui.focus = b;
    g_ui.hover = b;
    g_ui.press = b;
    ToriRSChrome_WidgetRemove(&g_ui, b);
    TEST_ASSERT(g_ui.focus == -1, "removal clears focus");
    TEST_ASSERT(g_ui.hover == -1, "removal clears hover");
    TEST_ASSERT(g_ui.press == -1, "removal clears press");
    TEST_ASSERT(g_ui.widgets[b].kind == TORIRS_CHROME_W_FREE, "removed slot is marked free");

    /* The list closed over the hole, in order, and skipped the dead slot. */
    {
        int seen = 0;
        for( int w = g_ui.panels[panel].first_widget; w >= 0; w = g_ui.widgets[w].next )
        {
            TEST_ASSERT(w != b, "removed widget is off the panel's row list");
            seen++;
        }
        TEST_ASSERT(seen == 2, "two rows survive the removal");
        TEST_ASSERT(g_ui.panels[panel].last_widget == c, "tail still points at the last row");
    }

    /* The next add lands in the vacated slot rather than growing the array. */
    reused = ToriRSChrome_Label(&g_ui, panel, "d");
    TEST_ASSERT(reused == b, "the free slot is recycled");
    TEST_ASSERT(g_ui.free_widget == -1, "free list empties as it is drained");

    /* Removing the tail moves the tail; removing the head moves the head. */
    ToriRSChrome_WidgetRemove(&g_ui, reused);
    TEST_ASSERT(g_ui.panels[panel].last_widget == c, "tail follows a tail removal");
    ToriRSChrome_WidgetRemove(&g_ui, a);
    TEST_ASSERT(g_ui.panels[panel].first_widget == c, "head follows a head removal");

    /* Clearing a panel frees the rest and leaves the panel itself standing. */
    ToriRSChrome_PanelClearWidgets(&g_ui, panel);
    TEST_ASSERT(g_ui.panels[panel].first_widget == -1, "cleared panel has no rows");
    TEST_ASSERT(g_ui.panels[panel].last_widget == -1, "cleared panel has no tail");
    TEST_ASSERT(g_ui.panel_count == 1, "clearing rows does not remove the panel");
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.panels[panel].last_rect.w > 0, "an emptied panel still draws");

    /* And a rebuild after a clear stays inside the array: this is the property
     * the append-only version could not offer, and the reason a plugin panel
     * could only ever grow. */
    {
        int const before = g_ui.widget_count;
        for( int i = 0; i < 8; i++ )
            ToriRSChrome_Label(&g_ui, panel, "row");
        ToriRSChrome_PanelClearWidgets(&g_ui, panel);
        for( int i = 0; i < 8; i++ )
            ToriRSChrome_Label(&g_ui, panel, "row");
        TEST_ASSERT(g_ui.widget_count <= before + 8, "rebuilds recycle instead of growing");
    }
}

/* Tabs: which rows lay out, and the strip surviving its own switch. */
static void
test_debug_overlay_tabs(void)
{
    static char const* const titles[] = { "One", "Two", "Three" };
    int panel;
    int strip;
    int on_one;
    int on_two;
    int everywhere;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 200, "Tabbed");
    strip = ToriRSChrome_Tabs(&g_ui, panel, titles, 3, 0);
    TEST_ASSERT(strip >= 0, "tab strip is created");
    TEST_ASSERT(g_ui.widgets[strip].tab == -1, "the strip belongs to no single tab");

    everywhere = ToriRSChrome_Label(&g_ui, panel, "always");
    ToriRSChrome_PanelBeginTab(&g_ui, panel, 0);
    on_one = ToriRSChrome_Label(&g_ui, panel, "first");
    ToriRSChrome_PanelBeginTab(&g_ui, panel, 1);
    on_two = ToriRSChrome_Label(&g_ui, panel, "second");
    ToriRSChrome_PanelBeginTab(&g_ui, panel, -1);

    TEST_ASSERT(g_ui.widgets[on_one].tab == 0, "BeginTab stamps the rows after it");
    TEST_ASSERT(g_ui.widgets[on_two].tab == 1, "and the stamp follows the last BeginTab");
    TEST_ASSERT(g_ui.widgets[everywhere].tab == -1, "rows added before any BeginTab are global");

    /* Tab 0 showing: its row is laid out, the other tab's is not. */
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.widgets[on_one].h > 0, "the active tab's row lays out");
    TEST_ASSERT(g_ui.widgets[on_two].h == 0, "an inactive tab's row does not");
    TEST_ASSERT(g_ui.widgets[everywhere].h > 0, "a global row lays out on every tab");
    TEST_ASSERT(g_ui.widgets[strip].h > 0, "the strip lays out");

    ToriRSChrome_PanelSetActiveTab(&g_ui, panel, 1);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.widgets[on_one].h == 0, "switching hides the old tab's row");
    TEST_ASSERT(g_ui.widgets[on_two].h > 0, "switching shows the new tab's row");
    TEST_ASSERT(g_ui.widgets[everywhere].h > 0, "a global row survives the switch");
    TEST_ASSERT(g_ui.widgets[strip].h > 0, "the strip survives the switch");
    TEST_ASSERT(
        ToriRSChrome_PanelActiveTab(&g_ui, panel) == 1, "the panel reports its active tab");
    TEST_ASSERT(g_ui.widgets[strip].selected == 1, "the strip's own selection follows");

    /* A hidden row on the active tab stays hidden: the two flags are AND-ed,
     * which is the reason `tab` is not folded into `hidden`. */
    ToriRSChrome_SetHidden(&g_ui, on_two, 1);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.widgets[on_two].h == 0, "hidden beats active-tab");
    ToriRSChrome_SetHidden(&g_ui, on_two, 0);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.widgets[on_two].h > 0, "unhiding on the active tab brings it back");

    /* Clicking a tab switches it, through the real input path. */
    {
        struct ToriRSChromeWidget const* s = &g_ui.widgets[strip];
        int const x = s->x + 2;
        int const y = s->y + s->h / 2;
        ToriRSChrome_MouseMove(&g_ui, x, y);
        ToriRSChrome_MouseDown(&g_ui, x, y);
        ToriRSChrome_MouseUp(&g_ui, x, y);
        TEST_ASSERT(ToriRSChrome_PanelActiveTab(&g_ui, panel) == 0, "clicking tab 0 selects it");
        TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == strip, "the switch is reported");
    }
}

/* Buttons: a box that presses, and a hit area that is the box and not the row. */
static void
test_debug_overlay_button(void)
{
    int panel;
    int button;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 240, "P");
    button = ToriRSChrome_Button(&g_ui, panel, "Save");
    ToriRSChrome_Build(&g_ui);

    TEST_ASSERT(g_ui.widgets[button].h > 0, "a button lays out");
    TEST_ASSERT(
        g_ui.widgets[button].w < 240 - 2, "a button is sized to its caption, not to the row");

    /* Press and release inside activates. */
    {
        int const x = g_ui.widgets[button].x + g_ui.widgets[button].w / 2;
        int const y = g_ui.widgets[button].y + g_ui.widgets[button].h / 2;
        ToriRSChrome_MouseMove(&g_ui, x, y);
        ToriRSChrome_MouseDown(&g_ui, x, y);
        ToriRSChrome_MouseUp(&g_ui, x, y);
        TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == button, "a click activates the button");
    }

    /* The strip to the right of the caption is not the button. */
    {
        int const x = g_ui.widgets[button].x + g_ui.widgets[button].w + 8;
        int const y = g_ui.widgets[button].y + g_ui.widgets[button].h / 2;
        TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, x, y) != button, "past the box is not the button");
    }
}

/*
 * A colour row that straddles the scroll fold paints nothing below the panel.
 * The swatch and the field frame were always clipped to the panel; the hex
 * text took the field's inner box as its clip and was drawn whole under the
 * panel, over whatever the game had there.
 */
static void
test_debug_overlay_colorpick_fold(void)
{
    int panel;
    int pick;
    int count;
    struct ToriRSChromePrim const* prims;
    struct ToriRSChromeRect rect;
    int hex_prims = 0;
    int full_h;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 220, "Fold");
    for( int i = 0; i < 3; i++ )
        (void)ToriRSChrome_Checkbox(&g_ui, panel, "row", 0);
    pick = ToriRSChrome_ColorPick(&g_ui, panel, "Colour", 0x1234);
    for( int i = 0; i < 12; i++ )
        (void)ToriRSChrome_Checkbox(&g_ui, panel, "row", 0);
    ToriRSChrome_PanelSetFixedWidth(&g_ui, panel, 220);
    ToriRSChrome_PanelSetScrollable(&g_ui, panel, 1);
    ToriRSChrome_Build(&g_ui);
    full_h = g_ui.widgets[pick].h;
    TEST_ASSERT(full_h > 0, "the colour row is laid out at rest");

    /* Cut the panel through the middle of the colour row's box, then rebuild:
     * the row now straddles the fold, and the layout trims its hit box to the
     * visible part, which is how a straddling row shows in the widget table. */
    rect = g_ui.panels[panel].last_rect;
    g_ui.panels[panel].fixed_h = g_ui.widgets[pick].y + full_h / 2 - rect.y + full_h / 4;
    g_ui.panels[panel].dirty = 1;
    g_ui.dirty = 1;
    ToriRSChrome_Build(&g_ui);
    rect = g_ui.panels[panel].last_rect;
    TEST_ASSERT(g_ui.widgets[pick].h > 0, "the colour row is still in view");
    TEST_ASSERT(g_ui.widgets[pick].h < full_h, "the colour row straddles the fold");

    prims = ToriRSChrome_Prims(&g_ui, &count);
    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT )
            continue;
        if( prims[i].text[0] == '#' )
            hex_prims++;
        TEST_ASSERT(
            prims[i].clip.y + prims[i].clip.h <= rect.y + rect.h,
            "no text clip extends below the panel");
    }
    TEST_ASSERT(hex_prims == 1, "the hex text is still drawn (clipped), once");
}

/*
 * Panel scrolling: rows below the fold become reachable rather than dropped,
 * and a row scrolled out of view stops taking clicks.
 */
static void
test_debug_overlay_panel_scroll(void)
{
    int panel;
    int rows[24];
    int line;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 160, "Scroller");
    for( int i = 0; i < 24; i++ )
        rows[i] = ToriRSChrome_Checkbox(&g_ui, panel, "row", 0);
    line = ToriRSChrome_FontLineBox(g_ui.theme.font_row, g_ui.scale);

    /* Hand-set short, and NOT scrollable yet: the old behaviour, rows dropped. */
    ToriRSChrome_PanelSetFixedWidth(&g_ui, panel, 160);
    g_ui.panels[panel].fixed_h = 6 * line;
    g_ui.panels[panel].dirty = 1;
    g_ui.dirty = 1;
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.widgets[rows[23]].h == 0, "unscrollable: the last row is dropped");

    /* Scrollable: the same panel can now reach it. */
    ToriRSChrome_PanelSetScrollable(&g_ui, panel, 1);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.panels[panel].content_h > g_ui.panels[panel].view_h, "content overflows");
    TEST_ASSERT(g_ui.widgets[rows[0]].h > 0, "the first row is in view at rest");
    TEST_ASSERT(g_ui.widgets[rows[23]].h == 0, "the last row is still below the fold at rest");

    /* Wheel down brings later rows into view and takes the first out of it. */
    {
        int const x = g_ui.panels[panel].last_rect.x + 4;
        int const y = g_ui.panels[panel].last_rect.y + g_ui.panels[panel].last_rect.h / 2;
        for( int i = 0; i < 40; i++ )
            ToriRSChrome_MouseWheel(&g_ui, x, y, -1);
        ToriRSChrome_Build(&g_ui);
        TEST_ASSERT(g_ui.panels[panel].scroll_y > 0, "the wheel scrolled the panel");
        TEST_ASSERT(g_ui.widgets[rows[23]].h > 0, "the last row scrolls into view");
        TEST_ASSERT(g_ui.widgets[rows[0]].h == 0, "the first row scrolls out of the hit test");

        /* Clamped at the end: scrolling forever does not run off. */
        TEST_ASSERT(
            g_ui.panels[panel].scroll_y == g_ui.panels[panel].content_h - g_ui.panels[panel].view_h,
            "scroll clamps to the end of the content");
    }

    /* Growing the panel past its content retires the scroll entirely. */
    g_ui.panels[panel].fixed_h = 0;
    g_ui.panels[panel].dirty = 1;
    g_ui.dirty = 1;
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.panels[panel].scroll_y == 0, "a panel that fits its content is not scrolled");
    TEST_ASSERT(g_ui.widgets[rows[0]].h > 0, "and every row is back");
}

/*
 * Replacing ONE row in place: the buffer executor's half of panel.reidentify.
 *
 * A page whose row keeps its place but not its identity is what the plugin
 * host's reidentify asks for. The chrome has to answer it without the two
 * things a rebuild costs: the reader's scroll position, and the identity of
 * every OTHER row (an executor shadow keyed on a serial would drop and
 * recreate each one). Widgets are always added at the END, so putting the
 * fresh row back where the old one stood is the move this pins.
 */
static void
test_debug_overlay_widget_reidentify_in_place(void)
{
    int panel;
    int rows[24];
    int serial[24];
    int before;
    int fresh;
    int scrolled;
    int line;
    int kept = 0;
    int order = 0;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 160, "Page");
    for( int i = 0; i < 24; i++ )
    {
        rows[i] = ToriRSChrome_Checkbox(&g_ui, panel, "row", 0);
        serial[i] = g_ui.widgets[rows[i]].serial;
    }
    line = ToriRSChrome_FontLineBox(g_ui.theme.font_row, g_ui.scale);
    ToriRSChrome_PanelSetFixedWidth(&g_ui, panel, 160);
    ToriRSChrome_PanelSetScrollable(&g_ui, panel, 1);
    g_ui.panels[panel].fixed_h = 6 * line;
    g_ui.panels[panel].dirty = 1;
    g_ui.dirty = 1;
    ToriRSChrome_Build(&g_ui);
    for( int i = 0; i < 8; i++ )
        ToriRSChrome_MouseWheel(
            &g_ui,
            g_ui.panels[panel].last_rect.x + 4,
            g_ui.panels[panel].last_rect.y + g_ui.panels[panel].last_rect.h / 2,
            -1);
    ToriRSChrome_Build(&g_ui);
    scrolled = g_ui.panels[panel].scroll_y;
    TEST_ASSERT(scrolled > 0, "the reader is part-way down the page");

    /* The replacement, exactly as the panel executor performs it. */
    before = ToriRSChrome_WidgetPrev(&g_ui, rows[11]);
    TEST_ASSERT(before == rows[10], "the row's predecessor is the row above it");
    ToriRSChrome_WidgetRemove(&g_ui, rows[11]);
    fresh = ToriRSChrome_Checkbox(&g_ui, panel, "row", 0);
    ToriRSChrome_WidgetMoveAfter(&g_ui, fresh, before);
    ToriRSChrome_Build(&g_ui);

    TEST_ASSERT(
        g_ui.panels[panel].scroll_y == scrolled,
        "the page keeps the scroll position the reader left it at");
    TEST_ASSERT(
        g_ui.widgets[fresh].serial != serial[11],
        "the replaced row carries an identity nothing was holding");
    for( int i = 0; i < 24; i++ )
        if( i != 11 && g_ui.widgets[rows[i]].serial == serial[i] )
            kept++;
    TEST_ASSERT(kept == 23, "every other row keeps its identity");

    /* Walking the panel's own list -- the order the executors emit in. */
    {
        int at = g_ui.panels[panel].first_widget;
        for( int i = 0; i < 24 && at >= 0; i++, at = g_ui.widgets[at].next )
            if( at == (i == 11 ? fresh : rows[i]) )
                order++;
        TEST_ASSERT(at == -1, "the row list still holds exactly the page's rows");
    }
    TEST_ASSERT(order == 24, "and in the order they were declared");
}

/*
 * A button that cannot be used says so and does nothing.
 *
 * Both halves. Greying the caption alone ships a control that reads as dead
 * and still fires; refusing the click alone ships one that looks live and
 * silently ignores the press.
 */
static void
test_debug_overlay_button_disabled(void)
{
    int panel;
    int commit;
    int box_x;
    int box_y;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 160, "Page");
    commit = ToriRSChrome_Button(&g_ui, panel, "Commit");
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(!ToriRSChrome_Disabled(&g_ui, commit), "a button is usable by default");

    ToriRSChrome_SetDisabled(&g_ui, commit, 1);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(ToriRSChrome_Disabled(&g_ui, commit), "and reports the state it was given");

    box_x = g_ui.widgets[commit].x + 2;
    box_y = g_ui.widgets[commit].y + g_ui.widgets[commit].h / 2;
    ToriRSChrome_MouseMove(&g_ui, box_x, box_y);
    ToriRSChrome_MouseDown(&g_ui, box_x, box_y);
    ToriRSChrome_MouseUp(&g_ui, box_x, box_y);
    TEST_ASSERT(
        ToriRSChrome_TakeActivated(&g_ui) != commit,
        "a click on a disabled button activates nothing");

    ToriRSChrome_SetDisabled(&g_ui, commit, 0);
    ToriRSChrome_Build(&g_ui);
    ToriRSChrome_MouseDown(&g_ui, box_x, box_y);
    ToriRSChrome_MouseUp(&g_ui, box_x, box_y);
    TEST_ASSERT(
        ToriRSChrome_TakeActivated(&g_ui) == commit,
        "and the same click on the enabled one does");
}

static void
test_debug_overlay_custom_region(void)
{
    struct ToriRSChromeRect region;
    struct ToriRSChromeRect clip;
    int panel;
    int custom;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(
        &g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 220, "Custom");
    custom = ToriRSChrome_Custom(&g_ui, panel, "Activity chart", 0);
    for( int i = 0; i < 10; i++ )
        ToriRSChrome_Label(&g_ui, panel, "later row");
    ToriRSChrome_PanelSetScrollable(&g_ui, panel, 1);
    g_ui.panels[panel].fixed_h = 110;
    g_ui.panels[panel].dirty = 1;
    g_ui.dirty = 1;

    TEST_ASSERT(ToriRSChrome_Build(&g_ui), "custom panel builds");
    TEST_ASSERT(
        g_ui.widgets[custom].kind == TORIRS_CHROME_W_CUSTOM,
        "a custom well is distinct from a label/model preview");
    TEST_ASSERT(
        ToriRSChrome_CustomRegion(&g_ui, custom, &region, &clip),
        "a partially visible custom well exposes its region and clip");
    TEST_ASSERT(
        region.h == TORIRS_CHROME_M_CUSTOM_H,
        "the default custom height is the shared logical metric");
    TEST_ASSERT(
        clip.x >= region.x && clip.y >= region.y &&
            clip.x + clip.w <= region.x + region.w &&
            clip.y + clip.h <= region.y + region.h && clip.h < region.h,
        "the custom clip is the visible intersection of the scrolling well");
    TEST_ASSERT(
        ToriRSChrome_HitTest(&g_ui, clip.x, clip.y) == custom,
        "the visible custom well owns pointer hit testing");

    {
        int local_x = -1;
        int local_y = -1;
        uint32_t generation = 99;
        uint32_t serial = 99;
        int const x = clip.x + clip.w / 2;
        int const y = clip.y + clip.h / 2;

        ToriRSChrome_MouseDown(&g_ui, x, y);
        ToriRSChrome_MouseUp(&g_ui, x, y);
        TEST_ASSERT(
            ToriRSChrome_TakeActivated(&g_ui) == custom &&
                ToriRSChrome_ActivationWasCustom(
                    &g_ui, &local_x, &local_y, &generation, &serial),
            "pointer-up inside the custom content reports a custom activation");
        TEST_ASSERT(
            local_x == (x - region.x) / ToriRSChrome_Scale(&g_ui) &&
                local_y == (y - region.y) / ToriRSChrome_Scale(&g_ui) &&
                generation == 0 && serial == 0,
            "surface activation coordinates are content-local and synchronously unfenced");
        TEST_ASSERT(
            ToriRSChrome_KeyChar(&g_ui, 'x') &&
                ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_LEFT),
            "focused custom chrome consumes keys instead of leaking them to the game");
        TEST_ASSERT(
            ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_ESCAPE) && g_ui.focus == -1,
            "Escape releases custom focus while remaining consumed");

        /* Its caption is panel chrome, not part of the plugin coordinate
         * system. It consumes the click but emits no custom action. */
        ToriRSChrome_MouseDown(&g_ui, region.x, region.y - 1);
        ToriRSChrome_MouseUp(&g_ui, region.x, region.y - 1);
        TEST_ASSERT(
            ToriRSChrome_TakeActivated(&g_ui) == -1,
            "a custom row caption cannot fabricate a region activation");
        TEST_ASSERT(
            !ToriRSChrome_CustomActivate(&g_ui, custom, -1, 0) &&
                !ToriRSChrome_CustomActivate(
                    &g_ui, custom, region.w / ToriRSChrome_Scale(&g_ui), 0) &&
                !ToriRSChrome_CustomActivate(
                    &g_ui, custom, 0, region.h / ToriRSChrome_Scale(&g_ui)),
            "out-of-bounds native custom coordinates are rejected");
    }

    ToriRSChrome_WidgetInvalidate(&g_ui, custom);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui), "custom pixel invalidation rebuilds once");
    TEST_ASSERT(!ToriRSChrome_Build(&g_ui), "an unchanged custom well remains retained");

    /* Scroll past it. Build must clear the old clip, not leave a ghost region
     * accepting pixels or pointer input at its former position. */
    for( int i = 0; i < 40; i++ )
        ToriRSChrome_MouseWheel(
            &g_ui,
            g_ui.panels[panel].last_rect.x + 4,
            g_ui.panels[panel].last_rect.y + g_ui.panels[panel].last_rect.h / 2,
            -1);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(
        !ToriRSChrome_CustomRegion(&g_ui, custom, &region, &clip) &&
            g_ui.widgets[custom].custom_clip_w == 0 &&
            g_ui.widgets[custom].custom_clip_h == 0,
        "a custom well scrolled away retains no drawable clip");
    /* ...but it is still the page's well to a presenter that scrolls the page
     * itself (the browser page's intent names it with well-local
     * coordinates): scrolled out of THIS window is not out of the page. Quest
     * Helper's quest list, below the hidden window's fold, took no click in
     * the browser before (live 2026-11-20). */
    {
        int local_x = -1;
        int local_y = -1;
        uint32_t generation = 99;
        uint32_t serial = 99;

        TEST_ASSERT(
            g_ui.widgets[custom].w == 0 && g_ui.widgets[custom].content_w > 0,
            "a scrolled-out row keeps its content width beside its zeroed hit box");
        TEST_ASSERT(
            ToriRSChrome_CustomActivate(&g_ui, custom, 4, 4) &&
                ToriRSChrome_TakeActivated(&g_ui) == custom &&
                ToriRSChrome_ActivationWasCustom(
                    &g_ui, &local_x, &local_y, &generation, &serial) &&
                local_x == 4 && local_y == 4,
            "an intent on a well scrolled out of the window is latched at its own coordinates");
        TEST_ASSERT(
            !ToriRSChrome_CustomActivate(
                &g_ui, custom,
                (g_ui.widgets[custom].content_w - 2) / ToriRSChrome_Scale(&g_ui), 0),
            "...and still bounded by the well's width");
    }
}

/* Find one TEXT primitive by its exact string. The display list is the only
 * place a caption's resolved position exists, so it is where a layout claim
 * has to be checked. */
static int
dbg_test_text_prim(char const* text, int* out_x, int* out_y)
{
    int count = 0;
    struct ToriRSChromePrim const* prims = ToriRSChrome_Prims(&g_ui, &count);

    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT || !prims[i].text )
            continue;
        if( strcmp(prims[i].text, text) != 0 )
            continue;
        if( out_x )
            *out_x = prims[i].x;
        if( out_y )
            *out_y = prims[i].y;
        return 1;
    }
    return 0;
}

/*
 * The label column FOLLOWS THE PANEL, and stacking follows the column.
 *
 * Photographed defect: Feature Flags at fullscreen is ~790 pixels wide, and
 * three of its sixteen rows -- "Overhead distance", "Middle-button drag",
 * "Held-item spell bit" -- drew their caption alone on one line with the
 * select full width underneath, while the other thirteen were caption-left /
 * select-right. The trip point was the AUTHORED 104-pixel column, which is the
 * column of the 320-logical pane it was measured for; at 790 there were six
 * hundred empty pixels beside the caption and those three rows wore a
 * different treatment for no reason a reader of the page could see.
 *
 * Both halves are asserted here, because a fix that simply stopped stacking
 * would be a caption sliced off by the box painted over it -- the defect
 * stacking was introduced to cure. @see dbg_row_label_stacked.
 *
 * MUTATION: pin dbg_row_label_w to DBG_LABEL_W and the wide half goes red.
 */
static void
test_debug_overlay_label_column_follows_panel(void)
{
    /* Two values short enough that neither is elided, so each row's value is
     * findable by its own string. */
    static char const* const ON_OFF[] = { "On", "Off" };
    /* The real caption, and the real trip point: wider than the authored
     * column and far narrower than a third of a canvas. */
    char const* const LONG = "Overhead distance";
    int long_w;
    int panel;
    int narrow_label_y = -1;
    int narrow_value_y = -1;
    int wide_label_y = -1;
    int wide_value_y = -1;
    int wide_value_x = -1;
    int wide_short_x = -1;

    ToriRSChrome_Init(&g_ui);
    long_w = ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, LONG);
    TEST_ASSERT(
        long_w + TORIRS_CHROME_M_ROW_NAME_GAP > TORIRS_CHROME_M_LABEL_W,
        "the fixture's caption really is wider than the authored column");
    TEST_ASSERT(
        long_w + TORIRS_CHROME_M_ROW_NAME_GAP < 700 / 3,
        "and really does fit a canvas-wide one");

    /* The authored pane: the caption has nowhere to go, so it takes a line of
     * its own and the box goes under it. 320 is the width the plugin window
     * opens at and the width the column was measured for. */
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 320, "Flags");
    TEST_ASSERT(
        ToriRSChrome_Dropdown(&g_ui, panel, LONG, ON_OFF, 2, 0) >= 0,
        "the narrow row was created");
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(
        dbg_test_text_prim(LONG, NULL, &narrow_label_y) &&
            dbg_test_text_prim("On", NULL, &narrow_value_y),
        "the narrow row drew both its caption and its value");
    TEST_ASSERT(
        narrow_value_y > narrow_label_y,
        "in a 320-wide pane a caption that does not fit still takes its own line");

    /* The same row in a canvas-wide panel. */
    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 780, "Flags");
    TEST_ASSERT(
        ToriRSChrome_Dropdown(&g_ui, panel, LONG, ON_OFF, 2, 0) >= 0,
        "the wide row was created");
    TEST_ASSERT(
        ToriRSChrome_Dropdown(&g_ui, panel, "Zoom", ON_OFF + 1, 1, 0) >= 0,
        "and a short-captioned row beside it");
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(
        dbg_test_text_prim(LONG, NULL, &wide_label_y) &&
            dbg_test_text_prim("On", &wide_value_x, &wide_value_y),
        "the wide row drew both its caption and its value");
    TEST_ASSERT(
        wide_value_y == wide_label_y,
        "a caption that FITS the panel's column shares the line with its box");
    TEST_ASSERT(
        dbg_test_text_prim("Off", &wide_short_x, NULL),
        "the short-captioned row drew its value too");
    /*
     * And the column is still ONE column. A fix that gave the long row an
     * offset of its own would un-stack it and leave the page ragged, which is
     * the property dbg_row_box_offset exists to hold.
     *
     * Compared at the value's CENTRE, because a select's value is centred in
     * its strip (@see test_debug_overlay_select_elides) -- two boxes at the
     * same x hold two differently-measured strings at two different x.
     */
    TEST_ASSERT(
        wide_value_x + ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, "On") / 2 ==
            wide_short_x +
                ToriRSChrome_MeasureText(g_ui.theme.font_row, 1, "Off") / 2,
        "and every labelled box in the panel still shares that one column");
}

/*
 * The plugin window's look puts every labelled dropdown under its label, a
 * short label's too, over the whole row; the other looks keep one that fits
 * beside it. "Renderer" beside its field cut "OpenGL ES 3 (Sailing OSRS)" to
 * "OpenGL ES" on a phone (2026-12-29).
 */
static void
test_debug_overlay_dropdown_label_above(void)
{
    static char const* const RENDERERS[] = { "Software", "OpenGL ES 3 (Sailing OSRS)" };

    for( int graphite = 0; graphite < 2; graphite++ )
    {
        int panel;
        int drop;
        int bare;
        int label_y = -1;
        int value_y = -1;
        int value_x = -1;
        int label_x = -1;

        ToriRSChrome_Init(&g_ui);
        ToriRSChrome_SetTheme(&g_ui, graphite ? &torirs_chrome_theme_graphite : &torirs_chrome_theme_osrs);
        panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 320, "Settings");
        drop = ToriRSChrome_Dropdown(&g_ui, panel, "Renderer", RENDERERS, 2, 1);
        bare = ToriRSChrome_Dropdown(&g_ui, panel, "", RENDERERS, 1, 0);
        TEST_ASSERT(drop >= 0 && bare >= 0, "the rows were created");
        ToriRSChrome_Build(&g_ui);
        TEST_ASSERT(dbg_test_text_prim("Renderer", &label_x, &label_y), "the label is drawn");
        if( !graphite )
        {
            TEST_ASSERT(g_ui.widgets[drop].h == g_ui.widgets[bare].h, "elsewhere a label that fits shares the line");
            continue;
        }
        TEST_ASSERT(
            dbg_test_text_prim("OpenGL ES 3 (Sailing OSRS)", &value_x, &value_y), "the whole value is drawn");
        TEST_ASSERT(value_y > label_y, "under its label");
        TEST_ASSERT(value_x < label_x + 40, "from the row's left edge");
        TEST_ASSERT(g_ui.widgets[drop].h == 2 * g_ui.widgets[bare].h, "a row two lines tall");
    }
}

/*
 * An open list FOLDS UP INTO THE SURFACE rather than off the bottom of it.
 *
 * Photographed defect: the last row of the fullscreen Feature Flags page
 * opened its nine-entry list downward, one entry was drawn against the window
 * edge with its glyphs cut through the middle, and the other eight were below
 * the canvas entirely -- unreachable, because the pointer cannot go there. The
 * list is deliberately allowed to escape its PANEL (a 320-wide settings window
 * has no room for one); it must not escape the canvas.
 *
 * MUTATION: delete the surface fold in dbg_dropdown_rect and the first half
 * goes red -- the list's rows land past `surface_h`.
 */
static void
test_debug_overlay_dropdown_folds_into_surface(void)
{
    static char const* const OPTIONS[] = {
        "alpha", "bravo", "charlie", "delta", "echo", "foxtrot",
    };
    int const surface_h = 200;
    int panel;
    int drop;
    int lowest = -1;
    int highest = -1;
    int drawn = 0;
    int count = 0;
    struct ToriRSChromePrim const* prims;
    struct ToriRSChromeWidget const* box;

    ToriRSChrome_Init(&g_ui);
    ToriRSChrome_SetSurface(&g_ui, 400, surface_h);
    /* Near the bottom of the surface, which is where the last rows of a
     * full-height window are. UNLABELLED, so the box starts at the row's own
     * left edge and the click below needs no opinion about the column. */
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 140, 380, "");
    drop = ToriRSChrome_Dropdown(&g_ui, panel, "", OPTIONS, 6, 0);
    TEST_ASSERT(drop >= 0, "the bottom row was created");
    ToriRSChrome_Build(&g_ui);

    box = &g_ui.widgets[drop];
    TEST_ASSERT(
        box->y + box->h + 6 * TORIRS_CHROME_M_DROP_LIST_ROW_H > surface_h,
        "the fixture's list really cannot fit below its own row");

    ToriRSChrome_MouseDown(&g_ui, box->x + 2, box->y + 2);
    ToriRSChrome_MouseUp(&g_ui, box->x + 2, box->y + 2);
    ToriRSChrome_Build(&g_ui);

    prims = ToriRSChrome_Prims(&g_ui, &count);
    for( int i = 0; i < count; i++ )
    {
        if( prims[i].kind != TORIRS_CHROME_PRIM_TEXT || !prims[i].text )
            continue;
        /* The CLOSED button carries the selected option's string too, and it
         * is not part of the list. */
        if( prims[i].y >= box->y && prims[i].y <= box->y + box->h )
            continue;
        for( int o = 0; o < 6; o++ )
        {
            if( strcmp(prims[i].text, OPTIONS[o]) != 0 )
                continue;
            drawn++;
            if( lowest < 0 || prims[i].y < lowest )
                lowest = prims[i].y;
            if( prims[i].y > highest )
                highest = prims[i].y;
        }
    }
    TEST_ASSERT(drawn == 6, "every option of the open list is drawn");
    TEST_ASSERT(lowest >= 0, "and none of them above the surface");
    TEST_ASSERT(
        highest < surface_h,
        "and none of them past the bottom of it: the list folded above its row");

    /* And no gratuitous flip: a row with room below still drops downward,
     * which is what the reference does and what a reader expects. */
    ToriRSChrome_Init(&g_ui);
    ToriRSChrome_SetSurface(&g_ui, 400, surface_h);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 0, 0, 380, "");
    drop = ToriRSChrome_Dropdown(&g_ui, panel, "", OPTIONS, 6, 0);
    ToriRSChrome_Build(&g_ui);
    box = &g_ui.widgets[drop];
    ToriRSChrome_MouseDown(&g_ui, box->x + 2, box->y + 2);
    ToriRSChrome_MouseUp(&g_ui, box->x + 2, box->y + 2);
    ToriRSChrome_Build(&g_ui);
    {
        /* Not the selection, so this string appears in the LIST and nowhere
         * else -- the closed button draws the first option. */
        int first_y = -1;
        TEST_ASSERT(
            dbg_test_text_prim("bravo", NULL, &first_y), "the top row's list drew");
        TEST_ASSERT(
            first_y > g_ui.widgets[drop].y + g_ui.widgets[drop].h,
            "a list with room below its row still opens downward");
    }
}

/* Index of the first TEXT primitive with exactly this string, or -1: where
 * in the display list -- that is, how far up the stack -- a caption is. */
static int
dbg_test_text_index(char const* text)
{
    int count = 0;
    struct ToriRSChromePrim const* prims = ToriRSChrome_Prims(&g_ui, &count);

    for( int i = 0; i < count; i++ )
        if( prims[i].kind == TORIRS_CHROME_PRIM_TEXT && prims[i].text &&
            strcmp(prims[i].text, text) == 0 )
            return i;
    return -1;
}

/* A digest of the display list's geometry and ink, for "the same list as
 * before". Field by field: a prim has padding a memcmp would read. */
static uint64_t
dbg_test_prims_digest(void)
{
    int count = 0;
    struct ToriRSChromePrim const* prims = ToriRSChrome_Prims(&g_ui, &count);
    uint64_t h = 1469598103934665603ull;

    for( int i = 0; i < count; i++ )
    {
        int const fields[] = { prims[i].kind, prims[i].x,      prims[i].y,     prims[i].w,
                               prims[i].h,    prims[i].filled, prims[i].trans, (int)prims[i].color,
                               prims[i].clip.x, prims[i].clip.y, prims[i].clip.w, prims[i].clip.h };
        for( int f = 0; f < (int)(sizeof(fields) / sizeof(fields[0])); f++ )
        {
            h ^= (uint64_t)(uint32_t)fields[f];
            h *= 1099511628211ull;
        }
    }
    h ^= (uint64_t)(uint32_t)count;
    return h;
}

static int
dbg_test_in_rect(int x, int y, struct ToriRSChromeRect r)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/*
 * The stacking order: ONE order for the drawing and for every hit test.
 *
 * The defect it replaces, as it was met in the map editor: panels were drawn
 * and hit in array order, a docked group's frame is created after the
 * floating panels, so a floating panel drew UNDER the group's title bar --
 * and a press on a panel's Close box went to whichever panel's Close box the
 * array walk met first at that point, covered or not.
 *
 * MUTATION: make dbg_z_under ignore the layer and the "over" halves go red;
 * drop the cover test from dbg_furniture_at and "a covered Close box is not
 * pressed through" goes red.
 */
static void
test_debug_overlay_layers(void)
{
    int alpha;
    int bravo;
    int charlie;
    int delta;
    int a_rows[6];
    int b_row;
    int c_row;
    int d_row;
    struct ToriRSChromeRect a_close;
    uint64_t base_digest;
    int ax;
    int ay;

    ToriRSChrome_Init(&g_ui);
    alpha = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 200, "Alpha");
    ToriRSChrome_PanelSetClosable(&g_ui, alpha, 1);
    for( int i = 0; i < 6; i++ )
        a_rows[i] = ToriRSChrome_Checkbox(&g_ui, alpha, "alpha row", 0);
    bravo = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 110, 10, 200, "Bravo");
    ToriRSChrome_PanelSetClosable(&g_ui, bravo, 1);
    b_row = ToriRSChrome_Checkbox(&g_ui, bravo, "bravo row", 0);
    ToriRSChrome_Build(&g_ui);

    TEST_ASSERT(ToriRSChrome_PanelLayer(&g_ui, alpha) == TORIRS_CHROME_LAYER_BASE, "a panel starts on the base layer");
    /* Everything on the base layer: the array is the order, as it always was. */
    TEST_ASSERT(
        dbg_test_text_index("Alpha") >= 0 && dbg_test_text_index("Alpha") < dbg_test_text_index("Bravo"),
        "base layer: the later panel is drawn later");
    /* A point both panels hold, on the first row of each. */
    ax = 150;
    ay = g_ui.widgets[a_rows[0]].y + 2;
    TEST_ASSERT(
        dbg_test_in_rect(ax, ay, ToriRSChrome_PanelRect(&g_ui, alpha)) &&
            dbg_test_in_rect(ax, ay, ToriRSChrome_PanelRect(&g_ui, bravo)),
        "the two panels overlap at the probe point");
    TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, ax, ay) == b_row, "base layer: and hit first");
    base_digest = dbg_test_prims_digest();

    /* Alpha's Close box lies under Bravo's title bar. A press there is
     * Bravo's -- its title -- and never closes the panel underneath. */
    a_close = ToriRSChrome_PanelCloseRect(&g_ui, alpha);
    TEST_ASSERT(a_close.w > 0, "Alpha has a Close box");
    {
        int const cx = a_close.x + a_close.w / 2;
        int const cy = a_close.y + a_close.h / 2;

        TEST_ASSERT(
            dbg_test_in_rect(cx, cy, ToriRSChrome_PanelRect(&g_ui, bravo)),
            "Alpha's Close box is under Bravo");
        TEST_ASSERT(ToriRSChrome_MouseDown(&g_ui, cx, cy) == 1, "the press over Bravo is consumed");
        ToriRSChrome_MouseUp(&g_ui, cx, cy);
        TEST_ASSERT(g_ui.panels[alpha].visible, "a covered Close box is not pressed through");
        TEST_ASSERT(g_ui.panels[bravo].visible, "and the panel on top is not closed by it either");
        (void)ToriRSChrome_TakeTitleClick(&g_ui);
    }

    /* A raise means nothing on the base layer. */
    ToriRSChrome_PanelRaise(&g_ui, alpha);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.panels[alpha].raise_serial == 0, "a base panel never raises");
    TEST_ASSERT(dbg_test_prims_digest() == base_digest, "and the display list is the one it was");

    /* Alpha floats: over Bravo in the drawing AND in the hit test. */
    ToriRSChrome_PanelSetLayer(&g_ui, alpha, TORIRS_CHROME_LAYER_FLOAT);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "a change of layer rebuilds");
    TEST_ASSERT(
        dbg_test_text_index("Alpha") > dbg_test_text_index("Bravo"),
        "a floating panel is drawn over a base one created after it");
    TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, ax, ay) == a_rows[0], "and is hit before it");
    {
        /* Its own Close box is now on top, and closes IT. */
        int const cx = a_close.x + a_close.w / 2;
        int const cy = a_close.y + a_close.h / 2;

        ToriRSChrome_MouseDown(&g_ui, cx, cy);
        ToriRSChrome_MouseUp(&g_ui, cx, cy);
        TEST_ASSERT(!g_ui.panels[alpha].visible, "the floating panel's Close box closes it");
        TEST_ASSERT(g_ui.panels[bravo].visible, "and not the panel whose title bar is under it");
        ToriRSChrome_PanelSetVisible(&g_ui, alpha, 1);
        ToriRSChrome_Build(&g_ui);
    }

    /* Back to the base layer: exactly the list there was before any of it. */
    ToriRSChrome_PanelSetLayer(&g_ui, alpha, TORIRS_CHROME_LAYER_BASE);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(dbg_test_prims_digest() == base_digest, "back on the base layer the display list is unchanged");
    ToriRSChrome_PanelSetLayer(&g_ui, alpha, TORIRS_CHROME_LAYER_FLOAT);

    /* Two floating panels: the one made floating last is in front; a press
     * inside the other brings that one forward; showing one brings it back. */
    charlie = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 60, 40, 200, "Charlie");
    c_row = ToriRSChrome_Checkbox(&g_ui, charlie, "charlie row", 0);
    ToriRSChrome_PanelSetLayer(&g_ui, charlie, TORIRS_CHROME_LAYER_FLOAT);
    ToriRSChrome_Build(&g_ui);
    {
        /* On Charlie's row, which lies over Alpha's rows. */
        int const px = g_ui.widgets[c_row].x + 40;
        int const py = g_ui.widgets[c_row].y + 2;
        /* On Alpha, left of Charlie's left edge. */
        int const qx = 30;
        int const qy = py;
        int under;
        int hit;

        TEST_ASSERT(
            dbg_test_in_rect(px, py, ToriRSChrome_PanelRect(&g_ui, alpha)) &&
                dbg_test_in_rect(px, py, ToriRSChrome_PanelRect(&g_ui, charlie)),
            "the two floating panels overlap at the probe point");
        TEST_ASSERT(
            !dbg_test_in_rect(qx, qy, ToriRSChrome_PanelRect(&g_ui, charlie)) &&
                dbg_test_in_rect(qx, qy, ToriRSChrome_PanelRect(&g_ui, alpha)),
            "and Alpha alone holds the press point");
        TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, px, py) == c_row, "the panel made floating last is in front");
        under = ToriRSChrome_HitTest(&g_ui, qx, qy);
        ToriRSChrome_MouseDown(&g_ui, qx, qy);
        ToriRSChrome_MouseUp(&g_ui, qx, qy);
        ToriRSChrome_Build(&g_ui);
        hit = ToriRSChrome_HitTest(&g_ui, px, py);
        TEST_ASSERT(
            hit >= 0 && hit != c_row && g_ui.widgets[hit].panel == alpha,
            "a press inside a floating panel raises it over the other");
        TEST_ASSERT(under >= 0, "the press was on a row of Alpha");
        TEST_ASSERT(
            dbg_test_text_index("Alpha") > dbg_test_text_index("Charlie"),
            "and it is drawn over it");

        ToriRSChrome_PanelSetVisible(&g_ui, charlie, 0);
        ToriRSChrome_Build(&g_ui);
        ToriRSChrome_PanelSetVisible(&g_ui, charlie, 1);
        ToriRSChrome_Build(&g_ui);
        TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, px, py) == c_row, "showing a floating panel brings it to the front");

        /* The host's own raise, with no press and no show. */
        ToriRSChrome_PanelRaise(&g_ui, alpha);
        ToriRSChrome_Build(&g_ui);
        hit = ToriRSChrome_HitTest(&g_ui, px, py);
        TEST_ASSERT(
            hit >= 0 && g_ui.widgets[hit].panel == alpha,
            "ToriRSChrome_PanelRaise brings a floating panel to the front");
    }

    /* The top layer is over every floating panel, raised or not. */
    delta = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 20, 70, 120, "Delta");
    d_row = ToriRSChrome_Checkbox(&g_ui, delta, "delta row", 0);
    ToriRSChrome_PanelSetLayer(&g_ui, delta, TORIRS_CHROME_LAYER_TOP);
    ToriRSChrome_Build(&g_ui);
    {
        int const px = g_ui.widgets[d_row].x + 4;
        int const py = g_ui.widgets[d_row].y + 2;

        TEST_ASSERT(
            dbg_test_in_rect(px, py, ToriRSChrome_PanelRect(&g_ui, alpha)),
            "the top-layer panel lies over Alpha");
        TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, px, py) == d_row, "a top-layer panel is over a floating one");
        ToriRSChrome_PanelRaise(&g_ui, alpha);
        ToriRSChrome_Build(&g_ui);
        TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, px, py) == d_row, "and no raise crosses a layer");
        TEST_ASSERT(
            dbg_test_text_index("Delta") > dbg_test_text_index("Alpha") &&
                dbg_test_text_index("Delta") > dbg_test_text_index("Charlie") &&
                dbg_test_text_index("Delta") > dbg_test_text_index("Bravo"),
            "it is drawn after every panel under it");
        TEST_ASSERT(ToriRSChrome_WantsPointer(&g_ui, px, py), "and the pointer over it is the chrome's");
    }
    ToriRSChrome_Init(&g_ui);
}

/* A SLIDER in a panel that scrolls gives the wheel to the panel unless it was
 * picked; in a panel with nothing to scroll the wheel steps it, as before. */
static void
test_debug_overlay_wheel_over_slider(void)
{
    int panel;
    int slider;
    int sx;
    int sy;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 220, "Brush");
    for( int i = 0; i < 3; i++ )
        (void)ToriRSChrome_Checkbox(&g_ui, panel, "row", 0);
    slider = ToriRSChrome_Slider(&g_ui, panel, "Radius", 1, 16, 4, 1);
    for( int i = 0; i < 14; i++ )
        (void)ToriRSChrome_Checkbox(&g_ui, panel, "row", 0);
    ToriRSChrome_PanelSetScrollable(&g_ui, panel, 1);
    ToriRSChrome_PanelSetFixedHeight(&g_ui, panel, 170);
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(g_ui.panels[panel].content_h > g_ui.panels[panel].view_h, "the panel has rows past its view");

    sx = g_ui.widgets[slider].x + g_ui.widgets[slider].w / 2;
    sy = g_ui.widgets[slider].y + g_ui.widgets[slider].h / 2;
    TEST_ASSERT(ToriRSChrome_HitTest(&g_ui, sx, sy) == slider, "the pointer rests on the slider");
    TEST_ASSERT(ToriRSChrome_MouseWheel(&g_ui, sx, sy, -1) == 1, "the wheel over it is consumed");
    TEST_ASSERT(ToriRSChrome_SliderValue(&g_ui, slider) == 4, "a slider nobody picked keeps its value");
    TEST_ASSERT(ToriRSChrome_TakeActivated(&g_ui) == -1, "and reports nothing");
    TEST_ASSERT(ToriRSChrome_PanelScroll(&g_ui, panel) > 0, "the panel scrolled instead");

    /* Picked -- it holds the focus -- the wheel is its own again. */
    ToriRSChrome_PanelSetScroll(&g_ui, panel, 0);
    ToriRSChrome_Build(&g_ui);
    (void)ToriRSChrome_FocusWidget(&g_ui, slider, 0);
    TEST_ASSERT(ToriRSChrome_MouseWheel(&g_ui, sx, sy, 1) == 1, "the wheel over the picked slider is consumed");
    TEST_ASSERT(ToriRSChrome_SliderValue(&g_ui, slider) == 3, "and steps it");
    TEST_ASSERT(ToriRSChrome_PanelScroll(&g_ui, panel) == 0, "without moving the panel");
    (void)ToriRSChrome_TakeActivated(&g_ui);
    (void)ToriRSChrome_FocusWidget(&g_ui, -1, 0);

    /* With every row in view the wheel has nothing else to do there. */
    g_ui.panels[panel].fixed_h = 0;
    g_ui.panels[panel].dirty = 1;
    g_ui.dirty = 1;
    ToriRSChrome_Build(&g_ui);
    sx = g_ui.widgets[slider].x + g_ui.widgets[slider].w / 2;
    sy = g_ui.widgets[slider].y + g_ui.widgets[slider].h / 2;
    TEST_ASSERT(ToriRSChrome_MouseWheel(&g_ui, sx, sy, -1) == 1, "the wheel over a slider in a panel that fits");
    TEST_ASSERT(ToriRSChrome_SliderValue(&g_ui, slider) == 4, "steps it unpicked, as it always did");
    ToriRSChrome_Init(&g_ui);
}

/* How many filled, see-through RECT prims are in this colour: the selection
 * band behind a field's text is the only one in the focus outline's colour. */
static int
dbg_test_veils_in(uint32_t color)
{
    int count = 0;
    int found = 0;
    struct ToriRSChromePrim const* prims = ToriRSChrome_Prims(&g_ui, &count);

    for( int i = 0; i < count; i++ )
        if( prims[i].kind == TORIRS_CHROME_PRIM_RECT && prims[i].filled && prims[i].trans > 0 &&
            prims[i].color == color )
            found++;
    return found;
}

/*
 * The text fields' selection: all of the focused field, or nothing -- and
 * the insert a paste is. The clipboard itself is the host's; what is pinned
 * here is what the chrome does with the text it is handed.
 */
static void
test_debug_overlay_select_all(void)
{
    int panel;
    int field;
    int area;
    int fx;
    int fy;
    char longer[TORIRS_CHROME_INPUT_MAX * 2 + 1];

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 8, 8, 260, "Record");
    field = ToriRSChrome_TextInput(&g_ui, panel, "Name", "abc");
    area = ToriRSChrome_TextArea(&g_ui, panel, "Notes", "one\ntwo", 3);
    ToriRSChrome_Build(&g_ui);

    TEST_ASSERT(ToriRSChrome_InputFocused(&g_ui) == -1, "no field holds the keyboard yet");
    TEST_ASSERT(!ToriRSChrome_InputSelectAll(&g_ui), "with none focused there is nothing to select");
    TEST_ASSERT(ToriRSChrome_InputInsertText(&g_ui, "x") == 0, "nor anywhere to insert");

    (void)ToriRSChrome_FocusWidget(&g_ui, field, 1);
    TEST_ASSERT(ToriRSChrome_InputFocused(&g_ui) == field, "the focused field is named");
    TEST_ASSERT(!ToriRSChrome_InputAllSelected(&g_ui), "focus alone selects nothing");
    TEST_ASSERT(ToriRSChrome_InputSelectAll(&g_ui) == 1, "select all in a focused field");
    TEST_ASSERT(ToriRSChrome_InputAllSelected(&g_ui), "the content is all selected");
    TEST_ASSERT(g_ui.widgets[field].caret == 3, "and the caret is at its end");
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(dbg_test_veils_in(g_ui.theme.input_border_focus) == 1, "the selection is drawn as one band behind the text");

    /* A caret key drops it and then moves the caret as it always does. */
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_LEFT);
    TEST_ASSERT(!ToriRSChrome_InputAllSelected(&g_ui), "a caret move drops the selection");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "abc") == 0, "without touching the content");
    TEST_ASSERT(g_ui.widgets[field].caret == 2, "and moves the caret from the end");
    ToriRSChrome_Build(&g_ui);
    TEST_ASSERT(dbg_test_veils_in(g_ui.theme.input_border_focus) == 0, "the band is gone with it");

    /* Typing over the selection replaces the content. */
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    TEST_ASSERT(ToriRSChrome_KeyChar(&g_ui, 'x'), "a character typed over the selection is consumed");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "x") == 0, "and replaces the content");
    TEST_ASSERT(!ToriRSChrome_InputAllSelected(&g_ui) && g_ui.widgets[field].caret == 1, "leaving the caret after it");

    /* Backspace and Delete clear it. */
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    TEST_ASSERT(ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_BACKSPACE) == 1, "Backspace over the selection is consumed");
    TEST_ASSERT(ToriRSChrome_Text(&g_ui, field)[0] == '\0', "and clears the field in one press");
    ToriRSChrome_KeyChar(&g_ui, 'h');
    ToriRSChrome_KeyChar(&g_ui, 'i');
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_DELETE);
    TEST_ASSERT(ToriRSChrome_Text(&g_ui, field)[0] == '\0', "Delete clears it too");
    TEST_ASSERT(!ToriRSChrome_InputAllSelected(&g_ui), "and nothing is selected afterwards");

    /* The insert a paste is: control characters at the ends dropped, a run of
     * them inside one space, in a one-line field. */
    TEST_ASSERT(
        ToriRSChrome_InputInsertText(&g_ui, "\ta\r\nb\tc\r\n") == 5,
        "a pasted line with its line ends inserts five bytes");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "a b c") == 0, "line breaks and tabs become single spaces");
    TEST_ASSERT(g_ui.widgets[field].caret == 5, "the caret follows what went in");
    /* At the caret, not at the end. */
    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_HOME);
    TEST_ASSERT(ToriRSChrome_InputInsertText(&g_ui, "X") == 1, "an insert at the caret");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "Xa b c") == 0, "goes in where the caret is");
    /* Over a selection it replaces. */
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    TEST_ASSERT(ToriRSChrome_InputInsertText(&g_ui, "new") == 3, "an insert over the selection");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "new") == 0, "replaces the content");
    /* What the fonts cannot draw is not inserted, and a paste of nothing
     * usable leaves a selected field as it was. */
    TEST_ASSERT(ToriRSChrome_InputInsertText(&g_ui, "\xC3\xA9x") == 1, "bytes past printable ASCII are dropped");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "newx") == 0, "and the rest goes in");
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    TEST_ASSERT(ToriRSChrome_InputInsertText(&g_ui, "\xC3\xA9") == 0, "a paste with nothing the field can hold inserts nothing");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "newx") == 0, "and does not erase the selection it found");
    /* Cut at the field's capacity. */
    memset(longer, 'q', sizeof(longer) - 1);
    longer[sizeof(longer) - 1] = '\0';
    TEST_ASSERT(
        ToriRSChrome_InputInsertText(&g_ui, longer) == TORIRS_CHROME_INPUT_MAX - 1,
        "an insert longer than the field is cut at its capacity");
    TEST_ASSERT(
        (int)strlen(ToriRSChrome_Text(&g_ui, field)) == TORIRS_CHROME_INPUT_MAX - 1,
        "the field is full and still terminated");
    TEST_ASSERT(ToriRSChrome_InputInsertText(&g_ui, "more") == 0, "and a full field takes no more");

    /* A click drops the selection, even one that lands the caret where it was. */
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    fx = g_ui.widgets[field].x + g_ui.widgets[field].w - 4;
    fy = g_ui.widgets[field].y + 2;
    ToriRSChrome_MouseDown(&g_ui, fx, fy);
    ToriRSChrome_MouseUp(&g_ui, fx, fy);
    TEST_ASSERT(g_ui.focus == field && !ToriRSChrome_InputAllSelected(&g_ui), "a click in the field drops the selection");

    /* So does the focus moving on. */
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    (void)ToriRSChrome_FocusWidget(&g_ui, area, 0);
    TEST_ASSERT(ToriRSChrome_InputFocused(&g_ui) == area, "the multiline field takes the keyboard");
    TEST_ASSERT(!ToriRSChrome_InputAllSelected(&g_ui), "and the selection did not follow the focus");

    /* A multiline field keeps the line breaks of what is pasted. */
    (void)ToriRSChrome_FocusWidget(&g_ui, area, (int)strlen(ToriRSChrome_Text(&g_ui, area)));
    TEST_ASSERT(ToriRSChrome_InputInsertText(&g_ui, "\r\nthree") == 6, "a pasted line break in a multiline field");
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, area), "one\ntwo\nthree") == 0, "stays a line break");
    (void)ToriRSChrome_InputSelectAll(&g_ui);
    ToriRSChrome_KeyChar(&g_ui, 'z');
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, area), "z") == 0, "and select all works there the same way");

    /* The double-click: two presses in one one-line field inside the
     * double-click time select its content; slower, they are two clicks. */
    (void)ToriRSChrome_FocusWidget(&g_ui, field, 0);
    ToriRSChrome_SetText(&g_ui, field, "oak");
    ToriRSChrome_Build(&g_ui);
    fx = g_ui.widgets[field].x + g_ui.widgets[field].w - 4;
    fy = g_ui.widgets[field].y + 2;
    ToriRSChrome_Tick(&g_ui, 10000);
    ToriRSChrome_MouseDown(&g_ui, fx, fy);
    ToriRSChrome_MouseUp(&g_ui, fx, fy);
    TEST_ASSERT(!ToriRSChrome_InputAllSelected(&g_ui), "one click selects nothing");
    ToriRSChrome_Tick(&g_ui, 10000 + TORIRS_CHROME_DOUBLE_CLICK_MS + 50);
    ToriRSChrome_MouseDown(&g_ui, fx, fy);
    ToriRSChrome_MouseUp(&g_ui, fx, fy);
    TEST_ASSERT(!ToriRSChrome_InputAllSelected(&g_ui), "two clicks further apart than the double-click time select nothing");
    ToriRSChrome_Tick(&g_ui, 20000);
    ToriRSChrome_MouseDown(&g_ui, fx, fy);
    ToriRSChrome_MouseUp(&g_ui, fx, fy);
    ToriRSChrome_Tick(&g_ui, 20100);
    ToriRSChrome_MouseDown(&g_ui, fx, fy);
    ToriRSChrome_MouseUp(&g_ui, fx, fy);
    TEST_ASSERT(ToriRSChrome_InputAllSelected(&g_ui), "a double-click in a one-line field selects its content");
    ToriRSChrome_KeyChar(&g_ui, 'y');
    TEST_ASSERT(strcmp(ToriRSChrome_Text(&g_ui, field), "y") == 0, "which the next character replaces");
    ToriRSChrome_Init(&g_ui);
}

/* A text field that holds the keyboard shows no tooltip: the pointer is still
 * where it clicked, and the tip would sit on what is being typed against. */
static void
test_debug_overlay_no_tooltip_while_typing(void)
{
    int panel;
    int field;
    int fx;
    int fy;

    ToriRSChrome_Init(&g_ui);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 10, 10, 240, "Catalog");
    field = ToriRSChrome_TextInput(&g_ui, panel, "Find", "");
    ToriRSChrome_SetTooltip(&g_ui, field, "Type part of a name");
    (void)ToriRSChrome_Label(&g_ui, panel, "0 of 63,307");
    ToriRSChrome_Build(&g_ui);
    fx = g_ui.widgets[field].x + g_ui.widgets[field].w - 6;
    fy = g_ui.widgets[field].y + g_ui.widgets[field].h / 2;

    ToriRSChrome_Tick(&g_ui, 1000);
    ToriRSChrome_MouseMove(&g_ui, fx, fy);
    ToriRSChrome_Tick(&g_ui, 1010);
    ToriRSChrome_Tick(&g_ui, 1010 + TORIRS_CHROME_TOOLTIP_DELAY_MS);
    TEST_ASSERT(ToriRSChrome_TooltipWidget(&g_ui) == field, "a field nobody is typing in shows its tooltip");

    ToriRSChrome_MouseDown(&g_ui, fx, fy);
    ToriRSChrome_MouseUp(&g_ui, fx, fy);
    TEST_ASSERT(g_ui.focus == field, "the click gives the field the keyboard");
    ToriRSChrome_Tick(&g_ui, 3000);
    TEST_ASSERT(ToriRSChrome_TooltipWidget(&g_ui) == -1, "the tooltip comes down when the field takes the keyboard");
    ToriRSChrome_Tick(&g_ui, 3000 + 2 * TORIRS_CHROME_TOOLTIP_DELAY_MS);
    TEST_ASSERT(ToriRSChrome_TooltipWidget(&g_ui) == -1, "and stays down however long the pointer rests there");
    ToriRSChrome_KeyChar(&g_ui, 'o');
    ToriRSChrome_Tick(&g_ui, 6000);
    ToriRSChrome_Tick(&g_ui, 6000 + 2 * TORIRS_CHROME_TOOLTIP_DELAY_MS);
    TEST_ASSERT(ToriRSChrome_TooltipWidget(&g_ui) == -1, "typing does not bring it back");

    ToriRSChrome_KeyEdit(&g_ui, TORIRS_CHROME_KEY_ESCAPE);
    TEST_ASSERT(g_ui.focus == -1, "Escape gives the keyboard up");
    ToriRSChrome_Tick(&g_ui, 9000);
    ToriRSChrome_Tick(&g_ui, 9000 + TORIRS_CHROME_TOOLTIP_DELAY_MS);
    TEST_ASSERT(ToriRSChrome_TooltipWidget(&g_ui) == field, "and the tooltip is back once it has");
    ToriRSChrome_Init(&g_ui);
}

/* How many filled RECT prims in `color` lie wholly inside `box`. */
static int
dbg_test_fills_inside(struct ToriRSChromeRect box, uint32_t color)
{
    int count = 0;
    int found = 0;
    struct ToriRSChromePrim const* prims = ToriRSChrome_Prims(&g_ui, &count);

    for( int i = 0; i < count; i++ )
        if( prims[i].kind == TORIRS_CHROME_PRIM_RECT && prims[i].filled && prims[i].color == color &&
            prims[i].x >= box.x && prims[i].y >= box.y && prims[i].x + prims[i].w <= box.x + box.w &&
            prims[i].y + prims[i].h <= box.y + box.h )
            found++;
    return found;
}

/* Whether a filled RECT prim in `color` starts exactly at (x, y). */
static int
dbg_test_fill_at(int x, int y, uint32_t color)
{
    int count = 0;
    struct ToriRSChromePrim const* prims = ToriRSChrome_Prims(&g_ui, &count);

    for( int i = 0; i < count; i++ )
        if( prims[i].kind == TORIRS_CHROME_PRIM_RECT && prims[i].filled && prims[i].trans == 0 &&
            prims[i].color == color && prims[i].x == x && prims[i].y == y )
            return 1;
    return 0;
}

/*
 * The title bar's furniture where no art is in use: glyphs in the title's
 * ink, not accent-coloured blocks. Close is an X; Pop out and Dock are not.
 */
static void
test_debug_overlay_flat_furniture(void)
{
    int panel;
    struct ToriRSChromeRect close;
    struct ToriRSChromeRect pop;
    struct ToriRSChromeRect dock;
    uint32_t ink;
    uint32_t accent;
    int cell;
    int n;
    int gx;
    int gy;

    ToriRSChrome_Init(&g_ui);
    ToriRSChrome_SetTheme(&g_ui, &torirs_chrome_theme_default);
    panel = ToriRSChrome_PanelAdd(&g_ui, TORIRS_CHROME_PANEL_WINDOW, 20, 20, 240, "Flat");
    ToriRSChrome_PanelSetClosable(&g_ui, panel, 1);
    ToriRSChrome_PanelSetPoppable(&g_ui, panel, 1);
    ToriRSChrome_PanelSetDockable(&g_ui, panel, 1);
    (void)ToriRSChrome_Label(&g_ui, panel, "a row");
    ToriRSChrome_Build(&g_ui);
    ink = g_ui.theme.panel_title_text;
    accent = g_ui.theme.accent;
    close = ToriRSChrome_PanelCloseRect(&g_ui, panel);
    pop = ToriRSChrome_PanelPopOutRect(&g_ui, panel);
    dock = ToriRSChrome_PanelDockRect(&g_ui, panel);
    TEST_ASSERT(close.w > 0 && pop.w > 0 && dock.w > 0, "the three buttons have boxes");

    TEST_ASSERT(
        dbg_test_fills_inside(close, accent) == 0 && dbg_test_fills_inside(pop, accent) == 0 &&
            dbg_test_fills_inside(dock, accent) == 0,
        "no button is an accent-coloured block");
    TEST_ASSERT(
        dbg_test_fills_inside(close, ink) > 0 && dbg_test_fills_inside(pop, ink) > 0 &&
            dbg_test_fills_inside(dock, ink) > 0,
        "each is drawn in the title's ink");

    /* The glyph grid, as the chrome lays it: four sevenths of the box, in
     * cells of a fourteenth of it, centred. */
    cell = close.w / 14 > 1 ? close.w / 14 : 1;
    n = (close.w * 4 / 7) / cell;
    gx = close.x + (close.w - n * cell) / 2;
    gy = close.y + (close.h - n * cell) / 2;
    TEST_ASSERT(n >= 5, "the glyph has a grid to be drawn on");
    /* Close is an X: both top corners and both bottom corners are inked. */
    TEST_ASSERT(
        dbg_test_fill_at(gx, gy, ink) && dbg_test_fill_at(gx + (n - 1) * cell, gy, ink) &&
            dbg_test_fill_at(gx, gy + (n - 1) * cell, ink) &&
            dbg_test_fill_at(gx + (n - 1) * cell, gy + (n - 1) * cell, ink),
        "Close is an X, corner to corner");
    /* Pop out is not: its box sits low and left, so its own top-left cell is
     * empty and its bottom-left one is inked. */
    gx = pop.x + (pop.w - n * cell) / 2;
    gy = pop.y + (pop.h - n * cell) / 2;
    TEST_ASSERT(
        !dbg_test_fill_at(gx, gy, ink) && dbg_test_fill_at(gx, gy + (n - 1) * cell, ink),
        "Pop out is a box with an arrow leaving it, not an X");

    /* Nothing behind a button at rest; a faint backing under the pointer. */
    TEST_ASSERT(dbg_test_veils_in(ink) == 0, "a button at rest has no backing");
    ToriRSChrome_MouseMove(&g_ui, close.x + close.w / 2, close.y + close.h / 2);
    TEST_ASSERT(ToriRSChrome_Build(&g_ui) == 1, "hovering a button repaints it");
    TEST_ASSERT(dbg_test_veils_in(ink) == 1, "the hovered button gets a see-through backing");
    ToriRSChrome_Init(&g_ui);
}

void
test_debug_overlay(void)
{
    printf("TEST: debug overlay (measure / menu geometry / retained / damage / widgets)\n");

    test_debug_overlay_measure();
    test_debug_overlay_scaled_metrics();
    test_debug_overlay_scaled_layout();
    test_debug_overlay_menu_geometry();
    test_debug_overlay_retained();
    test_debug_overlay_damage();
    test_debug_overlay_border();
    test_debug_overlay_select_elides();
    test_debug_overlay_label_wraps();
    test_debug_overlay_key_value_stacks();
    test_debug_overlay_checkbox();
    test_debug_overlay_textinput();
    test_debug_overlay_textarea();
    test_debug_overlay_layout();
    test_debug_overlay_capacity();
    test_debug_overlay_emit_pass();
    test_debug_overlay_hidden();
    test_debug_overlay_table();
    test_debug_overlay_remove();
    test_debug_overlay_tabs();
    test_debug_overlay_button();
    test_debug_overlay_colorpick_fold();
    test_debug_overlay_panel_scroll();
    test_debug_overlay_widget_reidentify_in_place();
    test_debug_overlay_button_disabled();
    test_debug_overlay_custom_region();
    test_debug_overlay_label_column_follows_panel();
    test_debug_overlay_dropdown_label_above();
    test_debug_overlay_dropdown_folds_into_surface();
    test_debug_overlay_layers();
    test_debug_overlay_wheel_over_slider();
    test_debug_overlay_select_all();
    test_debug_overlay_no_tooltip_while_typing();
    test_debug_overlay_flat_furniture();
}
