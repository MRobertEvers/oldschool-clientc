/*
 * The plugin window over the chrome protocol (docs/CHROME_PROTOCOL.md).
 *
 * The page is ToriRSChrome's own retained panel, as on the SDL desktop: laid
 * out, hit tested and turned into a display list by the model. Here that list
 * becomes a PICTURE and the platform's executor paints it on a native surface.
 * The rail is painted here, from the copied snapshot.
 *
 * Two arrangements, chosen by the platform's own facts:
 *
 *   a mouse  the rail and the page are docked at the window's right, in the
 *            strip the platform makes room for (ToriRSChromeNativeWindow);
 *   a touch  the game keeps the whole window. A handle stands on the edge; the
 *            rail and the page open as a sheet over the left. A phone that
 *            keeps an empty margin on both sides of a notch has room for the
 *            rail in the one without it: it stands there, and there is no
 *            handle.
 */

#include "ui/torirs_chrome_exec_native.h"

#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_handle.h"
#include "ui/torirs_chrome_icons.h"
#include "ui/torirs_chrome_link.h"
#include "ui/torirs_chrome_rail.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The look, in dp. The canvas "ToriRS chrome redesign" is where it is drawn. */
#define NATIVE_RAIL_W 44
#define NATIVE_CELL_H 44
#define NATIVE_PLATE 36
#define NATIVE_PLATE_RADIUS 10
#define NATIVE_ICON 20
#define NATIVE_DOT 7
#define NATIVE_PAGE_W 300
#define NATIVE_SHEET_W 220
/* On a screen this wide the sheet has room for a longer line. */
#define NATIVE_WIDE_W 800
#define NATIVE_WIDE_SHEET_W 244
/* A rail in the margin begins below the screen's round corner. */
#define NATIVE_CORNER 41
#define NATIVE_POPOUT_W 320
#define NATIVE_POPOUT_H 480
#define NATIVE_HANDLE_LENGTH 46
#define NATIVE_HANDLE_DEPTH 26
#define NATIVE_HANDLE_RADIUS 10
#define NATIVE_HANDLE_GAP 2
/* A finger that has moved less than this is still pressing. */
#define NATIVE_SLOP 8
/* One wheel notch of the model, in dp of a trackpad's or a finger's travel. */
#define NATIVE_NOTCH 24

#define NATIVE_C_RAIL 0xFF111314u
#define NATIVE_C_BODY 0xFF17191Bu
#define NATIVE_C_INK 0xFFC9CFD2u
#define NATIVE_C_INK_HOVER 0xFFEEF1F2u
#define NATIVE_C_ACCENT 0xFFA8D4F5u
#define NATIVE_C_ON_ACCENT 0xFF0F1A22u
#define NATIVE_C_HOVER 0xFF24282Bu
#define NATIVE_C_ALERT 0xFFFF8A66u

/* Image ids: one space per source. */
#define NATIVE_IMAGE_RAIL 0x01000000u
#define NATIVE_IMAGE_SCENE 0x02000000u

#define NATIVE_INPUT_MAX 32
#define NATIVE_INTENT_MAX 8

/** A cell of the rail that is not a plugin. */
enum NativeCell
{
    NATIVE_CELL_NONE = -1,
    NATIVE_CELL_POPOUT = -2,
    NATIVE_CELL_CLOSE = -3
};

struct NativeKnownImage
{
    uint32_t id;
    uint32_t const* argb;
    int w;
    int h;
};

struct NativeExec
{
    struct ToriRSChromeLink link;
    struct ToriRSChromePaint paint;

    struct ToriRSChromeRailSnapshot rail;
    int rail_live;
    int rail_scroll;
    int rail_hover;
    int rail_pressed;
    /** A finger on the rail: where it has scrolled to, and that it does. */
    int rail_finger;
    int rail_finger_y;
    int rail_scrolling;
    uint32_t rail_press_generation;
    int rail_dirty;
    /** Which plugins have an icon on the platform. The pixels are not kept:
     *  after a restart the rail is asked to say everything again. */
    unsigned char rail_icon_known[TORIRS_CHROME_RAIL_ENTRY_MAX];
    int rail_lost;

    struct ToriRSChromeRailIntent intents[NATIVE_INTENT_MAX];
    int intent_count;
    uint64_t intent_sequence;

    /** begin() has been called and end() has not. */
    int open;
    int popped;
    /** A touch screen's sheet is up: the rail with a page beside it, and never
     *  the rail alone, which half covers the game's own keys. */
    int sheet;

    uint32_t rail_surface;
    uint32_t page_surface;
    uint32_t handle_surface;
    int page_is_window;

    struct ToriRSChromeHandlePlace handle_home;
    int handle_dragging;
    int handle_pressed;
    int handle_x;
    int handle_y;
    struct ToriRSChromeHandleBox blocked[NATIVE_BLOCKED_MAX];
    int blocked_count;

    /** What the model is given: one entry per thing that happened. */
    struct ToriRSChromeSurfaceInput input[NATIVE_INPUT_MAX];
    int input_count;
    int page_pressed;
    int page_x;
    int page_y;
    int page_scrolling;
    int page_travel;
    int resized;

    /** The images sent, grown as pages show them. */
    struct NativeKnownImage* known;
    int known_count;
    int known_capacity;

    /** Something that places a surface has moved. */
    int arrange;
    int strip_rail;
    int strip_page;
    int handle_dirty;
};

/** NULL until the client has plugins to show (ToriRSChromeExec_NativeShow), so
 *  that a client without them has no executor, no surface and no memory. */
static struct NativeExec* g_native;
/** Its `window` is NULL while the plugin window is not bound to this. */
static struct ToriRSChromeNativeWindow g_window;
static struct ToriRSChromeHandlePlace g_native_handle_home = { TORIRS_CHROME_HANDLE_LEFT, 311 };

static int
native_px(struct NativeExec const* n, int dp)
{
    struct ToriRSChromeFacts const* facts = ToriRSChromeLink_Facts(&n->link);

    assert(facts);
    return (int)((long long)dp * facts->dp_milli / 1000);
}

/** The scale as the model counts it, quarters, for measuring text. */
static int
native_q(struct NativeExec const* n)
{
    int const q = (int)((long long)ToriRSChromeLink_Facts(&n->link)->dp_milli *
                        TORIRS_CHROME_SCALE_Q_ONE / 1000);

    if( q > TORIRS_CHROME_SCALE_Q_MAX )
        return TORIRS_CHROME_SCALE_Q_MAX;
    return q < TORIRS_CHROME_SCALE_Q_MIN ? TORIRS_CHROME_SCALE_Q_MIN : q;
}

static int
native_touch(struct NativeExec const* n)
{
    struct ToriRSChromeFacts const* facts = ToriRSChromeLink_Facts(&n->link);

    return facts && facts->touch;
}

/** The margin without the notch, when the rail fits in it. @return its width,
 *  0 for no such margin. */
static int
native_margin(struct NativeExec const* n, int* out_x)
{
    struct ToriRSChromeFacts const* facts = ToriRSChromeLink_Facts(&n->link);
    int const left = facts->cutout == TORIRS_CHROME_CUTOUT_RIGHT;
    int const width = left ? facts->safe_left : facts->safe_right;

    *out_x = left ? 0 : facts->window_w - width;
    if( !facts->touch || (!left && facts->cutout != TORIRS_CHROME_CUTOUT_LEFT) )
        return 0;
    return width >= native_px(n, NATIVE_RAIL_W) ? width : 0;
}

/* ---- the rail ------------------------------------------------------------ */

/** What the last cell of the rail does: close the sheet on a phone, pop the
 *  page out on a desk that can. */
static int
native_rail_foot(struct NativeExec const* n)
{
    int x;

    if( native_touch(n) )
        return native_margin(n, &x) ? NATIVE_CELL_NONE : NATIVE_CELL_CLOSE;
    return n->open && ToriRSChromeLink_Facts(&n->link)->roles & 1u << TORIRS_CHROME_ROLE_WINDOW
               ? NATIVE_CELL_POPOUT
               : NATIVE_CELL_NONE;
}

static int
native_rail_top(struct NativeExec const* n)
{
    int x;

    return native_margin(n, &x) ? native_px(n, NATIVE_CORNER) : 0;
}

static int
native_rail_rows(struct NativeExec const* n, int h)
{
    int const cell = native_px(n, NATIVE_CELL_H);
    int const top = native_rail_top(n);
    /* The foot's cell, or the other corner. */
    int const rows = top > 0 ? (h - 2 * top) / cell : h / cell - 1;

    return rows < 1 ? 1 : rows;
}

/** Which entry stands in a row, NATIVE_CELL_NONE for no one. While they all fit,
 *  the client's own items stand at the foot, apart from the plugins; a rail too
 *  short for that is one list, and scrolls. */
static int
native_rail_entry_at(struct NativeExec const* n, int row, int rows)
{
    int const items = n->rail.entry_count - n->rail.item_count;
    int const gap = rows - n->rail.entry_count;

    if( gap <= 0 )
        return row + n->rail_scroll < n->rail.entry_count ? row + n->rail_scroll
                                                          : NATIVE_CELL_NONE;
    if( row < items )
        return row;
    return row >= items + gap ? row - gap : NATIVE_CELL_NONE;
}

static int
native_rail_scroll_max(struct NativeExec const* n, int h)
{
    int const over = n->rail.entry_count - native_rail_rows(n, h);

    return over > 0 ? over : 0;
}

static int
native_rail_cell_at(struct NativeExec const* n, int x, int y)
{
    int const cell = native_px(n, NATIVE_CELL_H);
    int const top = native_rail_top(n);
    int w;
    int h;
    int row;

    if( !ToriRSChromeLink_SurfaceSize(&n->link, n->rail_surface, &w, &h) || x < 0 || y < 0 ||
        x >= w || y >= h )
        return NATIVE_CELL_NONE;
    if( top == 0 && y >= h - cell )
        return native_rail_foot(n);
    if( y < top )
        return NATIVE_CELL_NONE;
    row = (y - top) / cell;
    if( row >= native_rail_rows(n, h) )
        return NATIVE_CELL_NONE;
    return native_rail_entry_at(n, row, native_rail_rows(n, h));
}

static void
native_glyph(
    struct NativeExec* n, int x, int y, int w, int h, uint32_t argb, char const* icon)
{
    int const q = native_q(n);
    int const line = ToriRSChrome_FontLineBoxQ(TORIRS_CHROME_FONT_ICON, q);
    int const base = ToriRSChrome_FontLineHeightQ(TORIRS_CHROME_FONT_ICON, q);
    int const width = ToriRSChrome_MeasureTextQ(TORIRS_CHROME_FONT_ICON, q, icon);

    ToriRSChromePaint_Text(
        &n->paint, TORIRS_CHROME_FONT_ICON, q, x + (w - width) / 2, y + (h - line) / 2 + base,
        argb, icon);
}

static void
native_paint_rail(struct NativeExec* n)
{
    int const cell = native_px(n, NATIVE_CELL_H);
    int const plate = native_px(n, NATIVE_PLATE);
    int const icon = native_px(n, NATIVE_ICON);
    int const dot = native_px(n, NATIVE_DOT);
    int w;
    int h;

    if( !ToriRSChromeLink_SurfaceSize(&n->link, n->rail_surface, &w, &h) )
        return;
    if( !n->rail_dirty && !ToriRSChromeLink_NeedsPicture(&n->link, n->rail_surface) )
        return;
    n->rail_dirty = 0;
    if( n->rail_scroll > native_rail_scroll_max(n, h) )
        n->rail_scroll = native_rail_scroll_max(n, h);
    ToriRSChromePaint_Begin(&n->paint);
    ToriRSChromePaint_Fill(&n->paint, 0, 0, w, h, 0, NATIVE_C_RAIL);
    for( int row = 0; row < native_rail_rows(n, h); row++ )
    {
        int const index = native_rail_entry_at(n, row, native_rail_rows(n, h));
        int const x = (w - plate) / 2;
        int const y = native_rail_top(n) + row * cell + (cell - plate) / 2;
        struct ToriRSChromeRailEntry const* entry;
        int on;
        int hover;

        if( index == NATIVE_CELL_NONE )
            continue;
        entry = &n->rail.entries[index];
        on = entry->on ||
             (n->rail.expanded && entry->plugin_index == n->rail.selected_entry);
        hover = index == n->rail_hover;
        if( on || hover )
            ToriRSChromePaint_Fill(
                &n->paint, x, y, plate, plate, native_px(n, NATIVE_PLATE_RADIUS),
                on ? NATIVE_C_ACCENT : NATIVE_C_HOVER);
        if( entry->kind == TORIRS_CHROME_RAIL_ENTRY_PLUGIN && entry->plugin_index >= 0 &&
            entry->plugin_index < TORIRS_CHROME_RAIL_ENTRY_MAX &&
            n->rail_icon_known[entry->plugin_index] )
            ToriRSChromePaint_Image(
                &n->paint, x + (plate - icon) / 2, y + (plate - icon) / 2, icon, icon,
                NATIVE_IMAGE_RAIL + (uint32_t)entry->plugin_index, 255);
        else
            native_glyph(
                n, x, y, plate, plate,
                on      ? NATIVE_C_ON_ACCENT
                : hover ? NATIVE_C_INK_HOVER
                        : NATIVE_C_INK,
                entry->kind == TORIRS_CHROME_RAIL_ENTRY_ITEM     ? entry->glyph
                : entry->kind == TORIRS_CHROME_RAIL_ENTRY_MANAGE ? TORIRS_CHROME_ICON_GRID
                                                                 : TORIRS_CHROME_ICON_LAYERS);
        if( entry->attention || entry->badge[0] )
            ToriRSChromePaint_Fill(
                &n->paint, x + plate - dot - native_px(n, 3), y + native_px(n, 3), dot, dot, dot,
                NATIVE_C_ALERT);
    }
    if( native_rail_foot(n) != NATIVE_CELL_NONE )
    {
        int const cell_id = native_rail_foot(n);

        native_glyph(
            n, 0, h - cell, w, cell, n->rail_hover == cell_id ? NATIVE_C_INK_HOVER : NATIVE_C_INK,
            native_touch(n) ? TORIRS_CHROME_ICON_CHEVRON_LEFT
            : n->popped     ? TORIRS_CHROME_ICON_DOCK
                            : TORIRS_CHROME_ICON_POP_OUT);
    }
    ToriRSChromeLink_SetPicture(&n->link, n->rail_surface, &n->paint);
}

/** A press of a cell: opens or closes its page, or is its item's to answer. */
static void
native_select(struct NativeExec* n, int entry, uint32_t generation)
{
    struct ToriRSChromeRailIntent* intent;

    if( entry < 0 || entry >= n->rail.entry_count || generation == 0 )
        return;
    /* Selection is desired state: the newest one takes the last place. */
    if( n->intent_count == NATIVE_INTENT_MAX )
        n->intent_count--;
    intent = &n->intents[n->intent_count++];
    memset(intent, 0, sizeof(*intent));
    intent->kind = TORIRS_CHROME_RAIL_INTENT_SELECT;
    intent->plugin_index = n->rail.entries[entry].plugin_index;
    if( n->rail.entries[entry].is_button )
    {
        intent->kind = TORIRS_CHROME_RAIL_INTENT_PRESS;
        intent->plugin_index = n->rail.entries[entry].item;
    }
    intent->selection_generation = generation;
    intent->sequence = ++n->intent_sequence;
}

/** Press the page last shown, or the list of plugins: opens it, and closes it
 *  when it is open. */
static void
native_select_last(struct NativeExec* n)
{
    int at = 0;

    for( int i = 0; i < n->rail.entry_count; i++ )
        if( n->rail.entries[i].plugin_index == n->rail.selected_entry )
            at = i;
    native_select(n, at, n->rail.selection_generation);
}

/* ---- which surfaces ------------------------------------------------------ */

/** The rail is called what the pointer is on, which an executor may show. */
static char const*
native_rail_title(struct NativeExec const* n)
{
    return n->rail_hover >= 0 && n->rail_hover < n->rail.entry_count
               ? n->rail.entries[n->rail_hover].title
               : "Plugins";
}

static void
native_want(
    struct NativeExec* n, struct ToriRSChromeSurfaceWant* wants, int* count, uint32_t* surface,
    int role, int x, int y, int w, int h, char const* title)
{
    struct ToriRSChromeSurfaceWant* want = &wants[*count];

    if( w <= 0 || h <= 0 )
    {
        *surface = 0;
        return;
    }
    if( !*surface )
        *surface = ToriRSChromeLink_NewSurface(&n->link);
    memset(want, 0, sizeof(*want));
    want->id = *surface;
    want->role = role;
    want->x = x;
    want->y = y;
    want->w = w;
    want->h = h;
    want->z = *count + 1;
    snprintf(want->title, sizeof(want->title), "%s", title);
    (*count)++;
}

static void
native_handle_room(struct NativeExec const* n, struct ToriRSChromeHandleRoom* room)
{
    struct ToriRSChromeFacts const* facts = ToriRSChromeLink_Facts(&n->link);

    room->window_w = facts->window_w;
    room->window_h = facts->window_h - facts->keyboard_h;
    room->length = native_px(n, NATIVE_HANDLE_LENGTH);
    room->depth = native_px(n, NATIVE_HANDLE_DEPTH);
    room->gap = native_px(n, NATIVE_HANDLE_GAP);
    room->blocked = n->blocked;
    room->blocked_count = n->blocked_count;
}

static void
native_arrange_touch(
    struct NativeExec* n, struct ToriRSChromeSurfaceWant* wants, int* count)
{
    struct ToriRSChromeFacts const* facts = ToriRSChromeLink_Facts(&n->link);
    int const rail = native_px(n, NATIVE_RAIL_W);
    int const h = facts->window_h - facts->keyboard_h;
    int const page =
        native_px(n, facts->window_w >= native_px(n, NATIVE_WIDE_W) ? NATIVE_WIDE_SHEET_W
                                                                    : NATIVE_SHEET_W);
    int margin_x;
    int const margin = native_margin(n, &margin_x);

    if( margin > 0 )
    {
        n->handle_surface = 0;
        native_want(
            n, wants, count, &n->rail_surface, TORIRS_CHROME_ROLE_RAIL, margin_x, 0, margin,
            facts->window_h, "Plugins");
        if( n->open )
            native_want(
                n, wants, count, &n->page_surface, TORIRS_CHROME_ROLE_PAGE,
                margin_x == 0 ? margin : margin_x - page, 0, page, h, "Plugin page");
        else
            n->page_surface = 0;
        return;
    }
    if( n->sheet )
    {
        n->handle_surface = 0;
        native_want(
            n, wants, count, &n->rail_surface, TORIRS_CHROME_ROLE_RAIL, facts->safe_left, 0, rail,
            h, "Plugins");
        if( n->open )
            native_want(
                n, wants, count, &n->page_surface, TORIRS_CHROME_ROLE_PAGE,
                facts->safe_left + rail, 0, page, h, "Plugin page");
        else
            n->page_surface = 0;
        return;
    }
    n->rail_surface = 0;
    n->page_surface = 0;
    {
        struct ToriRSChromeHandleRoom room;
        struct ToriRSChromeHandlePlace place;
        struct ToriRSChromeHandleBox box;

        native_handle_room(n, &room);
        if( n->handle_dragging )
        {
            place = ToriRSChromeHandle_FromPoint(&room, n->handle_x, n->handle_y);
            box = ToriRSChromeHandle_Box(&room, &place);
        }
        else if( !ToriRSChromeHandle_Place(&room, &n->handle_home, &place, &box) )
        {
            n->handle_surface = 0;
            return;
        }
        native_want(
            n, wants, count, &n->handle_surface, TORIRS_CHROME_ROLE_HANDLE, box.x, box.y, box.w,
            box.h, "Open plugins");
    }
}

static void
native_arrange_desk(struct NativeExec* n, struct ToriRSChromeSurfaceWant* wants, int* count)
{
    struct ToriRSChromeFacts const* facts = ToriRSChromeLink_Facts(&n->link);
    int const rail = n->strip_rail;
    int const page = n->strip_page;
    int const window = n->open && n->popped;

    n->handle_surface = 0;
    native_want(
        n, wants, count, &n->rail_surface, TORIRS_CHROME_ROLE_RAIL, facts->window_w - rail, 0,
        rail, facts->window_h, native_rail_title(n));
    /* A page changes its kind of surface: another surface, another id. */
    if( n->page_is_window != window )
        n->page_surface = 0;
    n->page_is_window = window;
    if( !n->open )
        n->page_surface = 0;
    else if( window )
        native_want(
            n, wants, count, &n->page_surface, TORIRS_CHROME_ROLE_WINDOW, 0, 0,
            native_px(n, NATIVE_POPOUT_W), native_px(n, NATIVE_POPOUT_H), "Plugins");
    else
        native_want(
            n, wants, count, &n->page_surface, TORIRS_CHROME_ROLE_PAGE,
            facts->window_w - rail - page, 0, page, facts->window_h, "Plugin page");
}

static void
native_arrange(struct NativeExec* n)
{
    struct ToriRSChromeSurfaceWant wants[TORIRS_CHROME_SURFACE_MAX];
    int count = 0;

    if( !ToriRSChromeLink_Facts(&n->link) || !n->rail_live )
        return;
    if( !native_touch(n) )
    {
        /* The platform makes the strip, and may make it another size. */
        int const rail = g_window.rail_width(g_window.window);
        int const page = g_window.page_width(g_window.window);

        n->arrange |= rail != n->strip_rail || page != n->strip_page;
        n->strip_rail = rail;
        n->strip_page = page;
    }
    if( !n->arrange )
        return;
    n->arrange = 0;
    n->handle_dirty = 1;
    if( native_touch(n) )
        native_arrange_touch(n, wants, &count);
    else
        native_arrange_desk(n, wants, &count);
    ToriRSChromeLink_SetSurfaces(&n->link, wants, count);
}

static void
native_paint_handle(struct NativeExec* n)
{
    struct ToriRSChromeHandleRoom room;
    int const radius = native_px(n, NATIVE_HANDLE_RADIUS);
    int w;
    int h;

    if( !ToriRSChromeLink_SurfaceSize(&n->link, n->handle_surface, &w, &h) )
        return;
    if( !n->handle_dirty && !ToriRSChromeLink_NeedsPicture(&n->link, n->handle_surface) )
        return;
    n->handle_dirty = 0;
    native_handle_room(n, &room);
    ToriRSChromePaint_Begin(&n->paint);
    /* Round on the side away from the edge: the plate runs on past the other. */
    {
        struct ToriRSChromeHandlePlace place = n->handle_home;
        struct ToriRSChromeHandleBox box;
        int x = 0;
        int y = 0;
        int pw = w;
        int ph = h;

        if( n->handle_dragging )
            place = ToriRSChromeHandle_FromPoint(&room, n->handle_x, n->handle_y);
        else
            (void)ToriRSChromeHandle_Place(&room, &n->handle_home, &place, &box);
        if( place.edge == TORIRS_CHROME_HANDLE_LEFT || place.edge == TORIRS_CHROME_HANDLE_RIGHT )
            pw += radius;
        else
            ph += radius;
        if( place.edge == TORIRS_CHROME_HANDLE_LEFT )
            x = -radius;
        if( place.edge == TORIRS_CHROME_HANDLE_TOP )
            y = -radius;
        ToriRSChromePaint_Fill(
            &n->paint, x, y, pw, ph, radius, n->handle_dragging ? NATIVE_C_ACCENT : NATIVE_C_BODY);
    }
    native_glyph(
        n, 0, 0, w, h, n->handle_dragging ? NATIVE_C_ON_ACCENT : NATIVE_C_INK_HOVER,
        TORIRS_CHROME_ICON_GRID);
    ToriRSChromeLink_SetPicture(&n->link, n->handle_surface, &n->paint);
}

/* ---- input --------------------------------------------------------------- */

static void
native_page_input(struct NativeExec* n, struct ToriRSChromeSurfaceInput const* input)
{
    /* The model is asked every frame; a queue this deep means it is not. */
    if( n->input_count == NATIVE_INPUT_MAX )
        return;
    n->input[n->input_count++] = *input;
}

static void
native_page_wheel(struct NativeExec* n, int x, int y, int pixels)
{
    struct ToriRSChromeSurfaceInput input;
    int const notch = native_px(n, NATIVE_NOTCH);

    n->page_travel += pixels;
    memset(&input, 0, sizeof(input));
    input.mouse_x = x;
    input.mouse_y = y;
    /* The model's wheel is up for positive, and whole notches. */
    input.wheel = -(n->page_travel / notch);
    n->page_travel %= notch;
    if( input.wheel )
        native_page_input(n, &input);
}

static void
native_page_report(struct NativeExec* n, struct ToriRSChromeReport const* r)
{
    struct ToriRSChromeSurfaceInput input;

    memset(&input, 0, sizeof(input));
    input.mouse_x = r->x;
    input.mouse_y = r->y;
    if( r->button != 0 )
        return;
    switch( r->kind )
    {
    case TORIRS_CHROME_INPUT_DOWN:
        n->page_pressed = 1;
        n->page_scrolling = 0;
        n->page_travel = 0;
        n->page_x = r->x;
        n->page_y = r->y;
        /* A finger may be about to scroll: the press waits for the lift. */
        if( !native_touch(n) )
        {
            input.mouse_down = 1;
            native_page_input(n, &input);
        }
        return;
    case TORIRS_CHROME_INPUT_MOVE:
        if( native_touch(n) && n->page_pressed )
        {
            if( !n->page_scrolling && abs(r->y - n->page_y) < native_px(n, NATIVE_SLOP) )
                return;
            n->page_scrolling = 1;
            native_page_wheel(n, n->page_x, r->y, n->page_y - r->y);
            n->page_y = r->y;
            return;
        }
        native_page_input(n, &input);
        return;
    case TORIRS_CHROME_INPUT_UP:
        if( native_touch(n) && !n->page_scrolling )
        {
            input.mouse_down = 1;
            native_page_input(n, &input);
            input.mouse_down = 0;
        }
        input.mouse_up = !native_touch(n) || !n->page_scrolling;
        n->page_pressed = 0;
        n->page_scrolling = 0;
        native_page_input(n, &input);
        /* A finger that has been lifted is over nothing. */
        if( native_touch(n) )
        {
            input.mouse_up = 0;
            input.mouse_x = -1;
            input.mouse_y = -1;
            native_page_input(n, &input);
        }
        return;
    case TORIRS_CHROME_INPUT_CANCEL:
    case TORIRS_CHROME_INPUT_LEAVE:
        /* Lifted outside everything: nothing is pressed or hovered. */
        input.mouse_x = -1;
        input.mouse_y = -1;
        input.mouse_up = r->kind == TORIRS_CHROME_INPUT_CANCEL && !native_touch(n);
        n->page_pressed = 0;
        n->page_scrolling = 0;
        native_page_input(n, &input);
        return;
    case TORIRS_CHROME_INPUT_SCROLL:
        native_page_wheel(n, r->x, r->y, r->amount);
        return;
    case TORIRS_CHROME_INPUT_KEY:
        input.edit_key = r->amount;
        native_page_input(n, &input);
        return;
    case TORIRS_CHROME_INPUT_TYPED:
        snprintf(input.text, sizeof(input.text), "%.*s", (int)sizeof(input.text) - 1, r->text);
        native_page_input(n, &input);
        return;
    default:
        return;
    }
}

static void native_set_popped(struct NativeExec* n, int popped);

static void
native_rail_scroll_by(struct NativeExec* n, int rows)
{
    int next = n->rail_scroll + rows;
    int max;
    int w;
    int h;

    if( !ToriRSChromeLink_SurfaceSize(&n->link, n->rail_surface, &w, &h) )
        return;
    max = native_rail_scroll_max(n, h);
    next = next > max ? max : next;
    next = next < 0 ? 0 : next;
    n->rail_dirty |= next != n->rail_scroll;
    n->rail_scroll = next;
}

static void
native_rail_report(struct NativeExec* n, struct ToriRSChromeReport const* r)
{
    int const at = native_rail_cell_at(n, r->x, r->y);

    if( r->button != 0 )
        return;
    switch( r->kind )
    {
    case TORIRS_CHROME_INPUT_DOWN:
        n->rail_pressed = at;
        n->rail_press_generation = n->rail.selection_generation;
        n->rail_finger = native_touch(n);
        n->rail_finger_y = r->y;
        n->rail_scrolling = 0;
        break;
    case TORIRS_CHROME_INPUT_MOVE:
        if( n->rail_finger )
        {
            int const cell = native_px(n, NATIVE_CELL_H);
            int const rows = (n->rail_finger_y - r->y) / cell;

            if( abs(r->y - n->rail_finger_y) >= native_px(n, NATIVE_SLOP) )
                n->rail_scrolling = 1;
            if( n->rail_scrolling )
                n->rail_pressed = NATIVE_CELL_NONE;
            n->rail_finger_y -= rows * cell;
            if( rows )
                native_rail_scroll_by(n, rows);
        }
        break;
    case TORIRS_CHROME_INPUT_UP:
        if( at != NATIVE_CELL_NONE && at == n->rail_pressed )
        {
            if( at >= 0 )
                native_select(n, at, n->rail_press_generation);
            else if( at == NATIVE_CELL_POPOUT )
                native_set_popped(n, !n->popped);
            else
                native_select_last(n);
        }
        n->rail_pressed = NATIVE_CELL_NONE;
        n->rail_finger = 0;
        break;
    case TORIRS_CHROME_INPUT_SCROLL:
        native_rail_scroll_by(n, r->amount > 0 ? 1 : -1);
        return;
    case TORIRS_CHROME_INPUT_CANCEL:
        n->rail_finger = 0;
        n->rail_pressed = NATIVE_CELL_NONE;
        break;
    default:
        break;
    }
    {
        int const hover = native_touch(n) || r->kind == TORIRS_CHROME_INPUT_LEAVE ||
                                  r->kind == TORIRS_CHROME_INPUT_CANCEL
                              ? NATIVE_CELL_NONE
                              : at;

        n->rail_dirty |= hover != n->rail_hover;
        n->rail_hover = hover;
    }
}

static void
native_handle_report(struct NativeExec* n, struct ToriRSChromeReport const* r)
{
    /* In the window: the surface moves under the finger. */
    switch( r->kind )
    {
    case TORIRS_CHROME_INPUT_DOWN:
        n->handle_pressed = 1;
        n->handle_x = r->window_x;
        n->handle_y = r->window_y;
        return;
    case TORIRS_CHROME_INPUT_MOVE:
        if( !n->handle_pressed )
            return;
        if( !n->handle_dragging && abs(r->window_x - n->handle_x) < native_px(n, NATIVE_SLOP) &&
            abs(r->window_y - n->handle_y) < native_px(n, NATIVE_SLOP) )
            return;
        n->handle_dragging = 1;
        n->handle_x = r->window_x;
        n->handle_y = r->window_y;
        return;
    case TORIRS_CHROME_INPUT_UP:
        if( n->handle_dragging )
        {
            struct ToriRSChromeHandleRoom room;
            struct ToriRSChromeHandleBox box;
            struct ToriRSChromeHandlePlace const dropped = (
                native_handle_room(n, &room),
                ToriRSChromeHandle_FromPoint(&room, r->window_x, r->window_y));

            /* Dropped on something of the game's: the free place beside it is
             * what the person chose. */
            if( !ToriRSChromeHandle_Place(&room, &dropped, &n->handle_home, &box) )
                n->handle_home = dropped;
        }
        else if( n->handle_pressed )
            native_select_last(n);
        n->handle_dragging = 0;
        n->handle_pressed = 0;
        return;
    case TORIRS_CHROME_INPUT_CANCEL:
        n->handle_dragging = 0;
        n->handle_pressed = 0;
        return;
    default:
        return;
    }
}

/* ---- the frame ----------------------------------------------------------- */

static void
native_restart(struct NativeExec* n)
{
    /* The images are gone with the surfaces. */
    n->known_count = 0;
    memset(n->rail_icon_known, 0, sizeof(n->rail_icon_known));
    n->rail_lost = 1;
    n->rail_dirty = 1;
    n->handle_dirty = 1;
}

static void
native_pump(struct NativeExec* n)
{
    struct ToriRSChromeReport r;

    while( ToriRSChromeLink_Next(&n->link, &r) )
    {
        /* Whatever happened, place the surfaces again. A still frame has no
         * report and gets to none of this. */
        n->arrange = 1;
        switch( r.message )
        {
        case TORIRS_CHROME_REPORT_FACTS:
            n->rail_dirty = 1;
            break;
        case TORIRS_CHROME_REPORT_RESTART:
            native_restart(n);
            break;
        case TORIRS_CHROME_REPORT_SURFACE_CLOSED:
        case TORIRS_CHROME_REPORT_SURFACE_REFUSED:
            /* A window the person closed, or that cannot be: dock the page. */
            if( r.id == n->page_surface && n->popped )
                native_set_popped(n, 0);
            break;
        case TORIRS_CHROME_REPORT_INPUT:
            if( r.id == n->page_surface )
                native_page_report(n, &r);
            else if( r.id == n->rail_surface )
                native_rail_report(n, &r);
            else if( r.id == n->handle_surface )
                native_handle_report(n, &r);
            break;
        default:
            break;
        }
    }
    native_arrange(n);
    if( ToriRSChromeLink_Facts(&n->link) )
    {
        native_paint_rail(n);
        native_paint_handle(n);
    }
}

static void
native_set_popped(struct NativeExec* n, int popped)
{
    if( popped == n->popped || !n->open )
        return;
    n->popped = popped;
    n->arrange = 1;
    if( popped )
        g_window.page_close(g_window.window);
    else
        (void)g_window.page_open(
            g_window.window, NATIVE_PAGE_W, NATIVE_POPOUT_H, "Plugins");
    n->rail_dirty = 1;
}

/* ---- the picture of the page --------------------------------------------- */

static int
native_ui_face(int font_slot)
{
    /* The game's bitmap faces have no file to give an executor. */
    switch( font_slot )
    {
    case TORIRS_CHROME_FONT_SMALL:
        return TORIRS_CHROME_FONT_UI_SMALL;
    case TORIRS_CHROME_FONT_MENU:
        return TORIRS_CHROME_FONT_UI_BOLD;
    case TORIRS_CHROME_FONT_BODY:
        return TORIRS_CHROME_FONT_UI;
    default:
        return font_slot;
    }
}

/** Send the pixels once, and again when a scene id shows another image. */
static int
native_scene_image(
    struct NativeExec* n, int scene_id, ToriRSChromeNative_Pixels pixels, void* pixels_user)
{
    struct NativeKnownImage now = { NATIVE_IMAGE_SCENE + (uint32_t)scene_id, NULL, 0, 0 };
    struct ToriRSChromeImage image;
    int at;

    if( !pixels(pixels_user, scene_id, &now.argb, &now.w, &now.h) )
        return 0;
    for( at = 0; at < n->known_count; at++ )
        if( n->known[at].id == now.id )
            break;
    if( at < n->known_count && memcmp(&n->known[at], &now, sizeof(now)) == 0 )
        return 1;
    if( at == n->known_capacity )
    {
        n->known_capacity = n->known_capacity ? n->known_capacity * 2 : 16;
        n->known = ToriMem_Realloc(
            ToriMem_Ui(), n->known, (size_t)n->known_capacity * sizeof(*n->known));
    }
    if( at == n->known_count )
        n->known_count++;
    n->known[at] = now;
    image.id = now.id;
    image.w = now.w;
    image.h = now.h;
    image.argb = now.argb;
    ToriRSChromeLink_SetImage(&n->link, &image);
    return 1;
}

static void
native_prim(
    struct NativeExec* n, struct ToriRSChromePrim const* p, int q,
    ToriRSChromeNative_Pixels pixels, void* pixels_user)
{
    uint32_t const argb = (p->color & 0xFFFFFFu) | (uint32_t)(255 - p->trans) << 24;

    switch( p->kind )
    {
    case TORIRS_CHROME_PRIM_RECT:
        if( p->filled )
            ToriRSChromePaint_Fill(&n->paint, p->x, p->y, p->w, p->h, p->radius, argb);
        else
            ToriRSChromePaint_Stroke(&n->paint, p->x, p->y, p->w, p->h, p->radius, 1, argb);
        return;
    case TORIRS_CHROME_PRIM_TEXT:
        ToriRSChromePaint_Text(
            &n->paint, native_ui_face(p->font_slot), q, p->x, p->y, 0xFF000000u | p->color,
            p->text);
        return;
    case TORIRS_CHROME_PRIM_LINE:
        if( p->line_direction )
            ToriRSChromePaint_Line(
                &n->paint, p->x, p->y + p->h, p->x + p->w, p->y, p->line_width ? p->line_width : 1,
                argb);
        else
            ToriRSChromePaint_Line(
                &n->paint, p->x, p->y, p->x + p->w, p->y + p->h, p->line_width ? p->line_width : 1,
                argb);
        return;
    case TORIRS_CHROME_PRIM_SPRITE:
        /* The theme wears no skin: only a plugin's own images come. */
        if( p->sprite_scene_id > 0 &&
            native_scene_image(n, p->sprite_scene_id, pixels, pixels_user) )
        {
            struct NativeKnownImage const* known = n->known;

            while( known->id != NATIVE_IMAGE_SCENE + (uint32_t)p->sprite_scene_id )
                known++;
            ToriRSChromePaint_Image(
                &n->paint, p->x, p->y, p->w > 0 ? p->w : known->w, p->h > 0 ? p->h : known->h,
                known->id, 255 - p->trans);
        }
        return;
    default:
        return;
    }
}

static void
native_surface_prims(
    void* user, struct ToriRSChromePrim const* prims, int count, int width, int height, int q,
    ToriRSChromeNative_Pixels pixels, void* pixels_user)
{
    struct NativeExec* n = g_native;

    (void)user;
    struct ToriRSChromeRect clip = { 0, 0, width, height };

    assert(n);
    ToriRSChromePaint_Begin(&n->paint);
    ToriRSChromePaint_Fill(&n->paint, 0, 0, width, height, 0, NATIVE_C_BODY);
    for( int i = 0; i < count; i++ )
    {
        if( memcmp(&clip, &prims[i].clip, sizeof(clip)) != 0 )
        {
            clip = prims[i].clip;
            ToriRSChromePaint_Clip(&n->paint, clip.x, clip.y, clip.w, clip.h);
        }
        native_prim(n, &prims[i], q, pixels, pixels_user);
    }
    ToriRSChromeLink_SetPicture(&n->link, n->page_surface, &n->paint);
}

static int
native_surface_stale(void* user)
{
    struct NativeExec* n = g_native;

    (void)user;

    return ToriRSChromeLink_NeedsPicture(&n->link, n->page_surface);
}

/* ---- the vtable ---------------------------------------------------------- */

static int
native_rail_sync(void* user, struct ToriRSChromeRailSnapshot const* snapshot)
{
    struct NativeExec* n = g_native;

    (void)user;
    assert(snapshot);
    /* Not shown yet: the rail keeps asking. */
    if( !n )
        return 0;
    n->rail = *snapshot;
    n->rail_live = 1;
    n->rail_dirty = 1;
    n->arrange = 1;
    return 1;
}

static int
native_rail_icon(void* user, struct ToriRSChromeRailIcon const* icon)
{
    struct NativeExec* n = g_native;
    struct ToriRSChromeImage image;

    (void)user;
    assert(icon);
    if( !n )
        return 0;
    if( icon->plugin_index < 0 || icon->plugin_index >= TORIRS_CHROME_RAIL_ENTRY_MAX )
        return 0;
    n->rail_dirty = 1;
    n->rail_icon_known[icon->plugin_index] = icon->width > 0 && icon->height > 0;
    if( !n->rail_icon_known[icon->plugin_index] )
        return 1;
    image.id = NATIVE_IMAGE_RAIL + (uint32_t)icon->plugin_index;
    image.w = icon->width;
    image.h = icon->height;
    image.argb = icon->argb;
    ToriRSChromeLink_SetImage(&n->link, &image);
    return 1;
}

static int
native_rail_poll(void* user, struct ToriRSChromeRailIntent* out, int max)
{
    struct NativeExec* n = g_native;
    int count;

    (void)user;
    assert(out);
    if( !n )
        return 0;
    /* Asked every frame, page or no page: this is the frame's one pump. */
    native_pump(n);
    count = n->intent_count < max ? n->intent_count : max;
    memcpy(out, n->intents, (size_t)count * sizeof(*out));
    n->intent_count -= count;
    memmove(n->intents, n->intents + count, (size_t)n->intent_count * sizeof(*out));
    return count;
}

static int
native_begin(void* user)
{
    struct NativeExec* n = g_native;

    (void)user;
    if( !n )
        return 0;
    if( !ToriRSChromeLink_Facts(&n->link) )
        native_pump(n);
    if( !ToriRSChromeLink_Facts(&n->link) )
        return 0;
    if( native_touch(n) )
        n->sheet = 1;
    else if( !g_window.page_open(g_window.window, NATIVE_PAGE_W, NATIVE_POPOUT_H, "Plugins") )
        return 0;
    n->open = 1;
    n->popped = 0;
    n->input_count = 0;
    n->arrange = 1;
    n->rail_dirty = 1;
    return 1;
}

static void
native_end(void* user)
{
    struct NativeExec* n = g_native;

    (void)user;
    if( !n || !n->open )
        return;
    if( !native_touch(n) && !n->popped )
        g_window.page_close(g_window.window);
    n->open = 0;
    n->popped = 0;
    n->sheet = 0;
    n->input_count = 0;
    n->arrange = 1;
    n->rail_dirty = 1;
}

static int
native_surface_size(void* user, int* out_w, int* out_h)
{
    struct NativeExec const* n = g_native;

    (void)user;

    assert(n);
    return n->open && ToriRSChromeLink_SurfaceSize(&n->link, n->page_surface, out_w, out_h);
}

static int
native_surface_input(void* user, struct ToriRSChromeSurfaceInput* out)
{
    struct NativeExec* n = g_native;

    (void)user;

    assert(n);
    assert(out);
    if( n->input_count == 0 )
        return 0;
    *out = n->input[0];
    n->input_count--;
    memmove(n->input, n->input + 1, (size_t)n->input_count * sizeof(n->input[0]));
    return 1;
}

static int
native_take_rail_lost(void* user)
{
    int lost;

    (void)user;
    if( !g_native )
        return 0;
    lost = g_native->rail_lost;
    g_native->rail_lost = 0;
    return lost;
}

int
ToriRSChromeExec_NativeActive(void)
{
    return g_window.window != NULL;
}

int
ToriRSChromeExec_NativeWantsBlocked(void)
{
    int x;

    return g_native && native_touch(g_native) && !g_native->sheet &&
           !native_margin(g_native, &x);
}

int
ToriRSChromeExec_NativeWindowSize(int* out_w, int* out_h)
{
    struct ToriRSChromeFacts const* const facts =
        g_native ? ToriRSChromeLink_Facts(&g_native->link) : NULL;

    assert(out_w);
    assert(out_h);
    if( !facts )
        return 0;
    *out_w = facts->window_w;
    *out_h = facts->window_h;
    return 1;
}

int
ToriRSChromeExec_NativeScaleQ(void)
{
    return g_native && ToriRSChromeLink_Facts(&g_native->link) ? native_q(g_native) : 0;
}

void
ToriRSChromeExec_NativeSetBlocked(struct ToriRSChromeHandleBox const* blocked, int count)
{
    assert(g_native);
    assert(count >= 0);
    assert(count <= NATIVE_BLOCKED_MAX);
    if( count == g_native->blocked_count &&
        (count == 0 || memcmp(g_native->blocked, blocked, (size_t)count * sizeof(*blocked)) == 0) )
        return;
    if( count > 0 )
        memcpy(g_native->blocked, blocked, (size_t)count * sizeof(*blocked));
    g_native->blocked_count = count;
    g_native->arrange = 1;
}

void
ToriRSChromeExec_NativeShow(void)
{
    struct ToriRSChromeExecutor executor;

    assert(g_window.window);
    if( g_native )
        return;
    g_native = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*g_native));
    g_native->rail_hover = NATIVE_CELL_NONE;
    g_native->rail_pressed = NATIVE_CELL_NONE;
    g_native->handle_home = g_native_handle_home;
    executor = g_window.executor(g_window.window);
    ToriRSChromeLink_Open(&g_native->link, &executor);
    native_pump(g_native);
    /* A phone's game keeps its whole window. */
    if( !native_touch(g_native) )
        (void)g_window.rail_open(g_window.window, NATIVE_RAIL_W, "Plugins");
}

void
ToriRSChromeExec_NativeShutdown(void)
{
    struct NativeExec* const n = g_native;

    memset(&g_window, 0, sizeof(g_window));
    if( !n )
        return;
    g_native_handle_home = n->handle_home;
    ToriRSChromeLink_Close(&n->link);
    ToriRSChromePaint_Free(&n->paint);
    if( n->known )
        ToriMem_Free(ToriMem_Ui(), n->known);
    ToriMem_Free(ToriMem_Ui(), n);
    g_native = NULL;
}

struct ToriRSChromeExec
ToriRSChromeExec_Native(struct ToriRSChromeNativeWindow const* window)
{
    struct ToriRSChromeExec exec;

    assert(window);
    assert(window->window);
    ToriRSChromeExec_NativeShutdown();
    g_window = *window;

    memset(&exec, 0, sizeof(exec));
    /* The state is made later; what identifies this binding is the window. */
    exec.user = &g_window;
    exec.begin = native_begin;
    exec.end = native_end;
    exec.rail_sync = native_rail_sync;
    exec.rail_icon = native_rail_icon;
    exec.rail_poll = native_rail_poll;
    exec.rail_items = 1;
    exec.take_rail_snapshot_request = native_take_rail_lost;
    exec.surface_size = native_surface_size;
    exec.surface_input = native_surface_input;
    exec.surface_prims = native_surface_prims;
    exec.surface_stale = native_surface_stale;
    return exec;
}
