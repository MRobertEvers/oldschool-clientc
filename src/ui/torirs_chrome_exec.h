#ifndef SRC_TORIRS_CHROME_EXEC_H
#define SRC_TORIRS_CHROME_EXEC_H

/*
 * ToriRSChrome executors — the seam between the retained widget model and
 * whatever actually presents it.
 *
 * The chrome (ui/uitree_debug_overlay.h) is a model that emits a display list
 * of rectangles, glyphs and sprites. That list is exactly the right altitude
 * for a rasteriser and the wrong one for a DOM <input>, which cannot be
 * reconstructed from RECT/TEXT/SPRITE. So this layer emits the chrome's own
 * vocabulary instead — panels, tabs, widgets, properties — and each web
 * executor maps a *checkbox* onto its DOM control.
 *
 * THE MODEL STAYS AUTHORITATIVE. An executor is a projection of it, never a
 * second copy of the truth: commands flow out, intents flow back, and an intent
 * is applied by mutating the model exactly as a click on the in-canvas chrome
 * would. That keeps the WEB and BROWSER projections aligned with the internal
 * in-canvas presenter and lets the whole seam be tested with no window.
 *
 * MUTATION JOURNAL, NO MODEL SCAN. Mutators record the changed node and
 * property in the retained model. Sync drains only those records and compares
 * each against what this executor was last told; it never scans every panel or
 * widget to discover work. Repeated writes coalesce, an idle tick is O(1), and
 * DOM controls survive their updates with focus and caret intact. A
 * complete walk is reserved for initial bind, rebind/reconnect, or explicit
 * queue-loss recovery.
 *
 * STRINGS ARE COPIED HERE. The chrome deliberately borrows: prim text points
 * into its widget, and a dropdown's options point at the caller's array. Those
 * lifetimes are fine inside one process and wrong the moment a command is
 * queued, posted to another thread, sent to a browser tab or written to a
 * recording. Every string entering a command is copied into it, and the borrow
 * stops at this boundary.
 *
 * NO ALLOCATION, and no dependency beyond the chrome header: an executor lives
 * or dies with a platform, but the seam has to build everywhere.
 */

#include "torirs_chrome_exec_kind.h"
#include "torirs_chrome_rail.h"
#include "uitree_debug_overlay.h"

#include <stdint.h>

/** Bytes of one command's string payload, terminator included. */
#define TORIRS_CHROME_TEXT_MAX TORIRS_CHROME_INPUT_MAX

/**
 * Complete atomic transaction capacity shared by WEB and BROWSER.
 *
 * 49152 since the map editor raised the model to 64 panels / 4,096 widgets and
 * added the row, span and graph pools (docs/MAPED_DESIGN.html #chrome); the
 * worst legal full snapshot is proved to fit by the _Static_assert beside the
 * serializer in torirs_chrome_exec.c. The JS reducers' caps
 * (plugin_chrome/runtime-source.js MAX_PAGE_COMMANDS, web/torirs_chrome.js
 * MAX_BATCH_COMMANDS) are this number too.
 */
#define TORIRS_CHROME_PROTOCOL_COMMAND_MAX 49152

/**
 * A LISTROW's SHAPE, carried in TORIRS_CHROME_CMD_WIDGET_ADD's `w`.
 *
 * Bits rather than a second field because both answers are shape -- they are
 * fixed for the life of the row, and a row that gained or lost either is
 * re-added rather than updated -- and the ADD is the one command that states a
 * widget's shape. A field of its own would be a command every executor has to
 * switch on for one widget kind.
 *
 * LOCKED is the roster's essential row: it has no second state, so it has no
 * switch at all and its name takes the column (@see ToriRS_PluginDef flags
 * and ToriRSChrome_ListRowLocked). LOCKED without ACTION is the distinct
 * semantic navigation-row shape; browser executors expose it as one native
 * button with `label` and `text` kept separate. Executors that never heard it drew the
 * switch anyway, unchecked -- a red cross beside Client Settings and Feature
 * Flags, which reads as two disabled plugins rather than as two that cannot be
 * disabled. A LOCKED row is always an ACTION row: with no switch, opening its
 * page is the only thing it does.
 */
#define TORIRS_CHROME_ROW_ACTION 0x1
#define TORIRS_CHROME_ROW_LOCKED 0x2
/* WIDGET_ADD `w` of a VLIST: TORIRS_CHROME_VLIST_CELLS (its rows are cells)
 * and TORIRS_CHROME_VLIST_CELLS_WIDE, defined beside ToriRSChrome_VListCells
 * (uitree_debug_overlay.h), which the model reads too. */

/**
 * What one command says.
 *
 * Coarse enough that an executor can switch on it and fine enough that nothing
 * has to be re-sent to say one thing changed. Panels and widgets are named by
 * their chrome handles, which are stable for as long as the widget lives --
 * removal is announced, so an executor never has to guess that one went away.
 */
enum ToriRSChromeCmdKind
{
    /** A frame's worth of deltas begins. Carries nothing; an executor that
     *  batches (a DOM layout pass, a BeginDeferWindowPos) opens here. */
    /**
     * A transaction opens. `value` is 1 when this one RESTATES A NEW PAGE and
     * 0 when it patches the page already up; on a restatement `serial` carries
     * that page's IDENTITY (0 when none is stated).
     *
     * That flag is the whole of how a page BOUNDARY reaches an executor, and
     * it travels here -- on the page stream, immediately ahead of the
     * commands that replace the page -- rather than being inferred from a
     * selection generation arriving on the rail channel.
     *
     * The distinction is not cosmetic, and getting it from the rail was a bug
     * factory. The application's shadow of what an executor holds and the
     * executor's own retained page are two caches of one thing; if they are
     * reset by two different signals then they are reset on two different
     * frames, and every ordering of those frames is a separate failure. Reset
     * first and the following restatement is emitted as a patch to a page that
     * is already gone; restate first and the reset that follows wipes it, with
     * the shadow now claiming the executor has a page it threw away -- so the
     * next transaction is empty and the pane stays blank until something
     * unrelated dirties the model.
     *
     * One signal, in the stream, in order. An executor that retains a page
     * drops it here and treats what follows as a complete image; one that does
     * not retain anything ignores the flag and is correct either way.
     */
    TORIRS_CHROME_CMD_SYNC_BEGIN = 1,
    /** ...and ends. An executor that batches commits here. */
    TORIRS_CHROME_CMD_SYNC_END,

    /** A panel appeared: `panel`, `value` = enum ToriRSChromePanelStyle, `text` =
     *  its title. Always the first command about that panel. */
    TORIRS_CHROME_CMD_PANEL_OPEN,
    /** A panel went away, or was hidden. Every widget of it is implicitly
     *  gone; an executor need not expect a REMOVE per row. */
    TORIRS_CHROME_CMD_PANEL_CLOSE,
    /** `text` = the new title. */
    TORIRS_CHROME_CMD_PANEL_TITLE,
    /** `x`, `y`, `w`, `h` = the panel's resolved box, in chrome pixels.
     *  Advisory: a browser executor may let its host window or page layout
     *  place and size the thing. */
    TORIRS_CHROME_CMD_PANEL_RECT,
    /**
     * `value` = which tab of this panel is showing.
     *
     * Not advisory, unlike the rect: a widget's `tab` says which tab OWNS it
     * and this says which one is up, and an executor needs both to decide what
     * to show. Without it a web executor can see that widget 7 belongs to
     * tab 2 and still have no idea whether tab 2 is the one in front -- which
     * is a window that draws every tab's controls at once.
     */
    TORIRS_CHROME_CMD_PANEL_TAB,

    /**
     * A widget appeared: `widget`, `value` = enum ToriRSChromeWidgetKind, `tab` =
     * which tab owns it (-1 = all), `label`/`text` = its initial strings.
     * Always the first command about that widget.
     *
     * Two fields of the rect ride this one command because they are the
     * widget's SHAPE rather than its state, and shape never changes after an
     * add -- a row that gained or lost one is a different row, and the panel
     * rebuild that changed it gives it a new serial, which the shadow answers
     * with a remove-then-add:
     *
     *   `w` -- a LISTROW's shape bits, TORIRS_CHROME_ROW_*, or a LABEL's
     *          enum ToriRSChromeLabelStyle.
     *   `h` -- a TEXTAREA is this many lines tall; a CUSTOM region is this
     *          many logical chrome pixels tall.
     *
     * `before_widget` states WHERE, because an ADD is no longer always an
     * append. A row can be re-identified in place -- same page, same
     * neighbours, new identity -- and the shadow answers that with a REMOVE
     * then an ADD. An executor that only ever appended moved that row to the
     * bottom of the page, silently, for every row that was not already last.
     */
    TORIRS_CHROME_CMD_WIDGET_ADD,
    /** A widget went away. Its handle may be reused by a later ADD. */
    TORIRS_CHROME_CMD_WIDGET_REMOVE,
    TORIRS_CHROME_CMD_WIDGET_LABEL,
    TORIRS_CHROME_CMD_WIDGET_TEXT,
    /** `value` = 0/1. */
    TORIRS_CHROME_CMD_WIDGET_CHECKED,
    /** `value` = 0/1. */
    TORIRS_CHROME_CMD_WIDGET_HIDDEN,
    /** `color` = 0xRRGGBB, 0 meaning "the theme's". */
    TORIRS_CHROME_CMD_WIDGET_COLOR,
    /**
     * `value` = the selected index, or -1.
     *
     * Two kinds put something else in it, both because the thing they have one
     * of IS a selection out of an ordered set, and a channel of its own would
     * be a command every executor has to switch on for one widget kind:
     *
     *   COLORPICK -- the packed HSL16 value. @see TORIRS_CHROME_W_COLORPICK.
     *   TEXTAREA  -- the first VISIBLE LINE of the box. A presentation whose
     *                control scrolls itself (a DOM textarea, a multiline EDIT)
     *                ignores it; one that draws its own lines (the CS2 window)
     *                needs it, or a long list always shows its first four
     *                lines while the user types on the twelfth.
     */
    TORIRS_CHROME_CMD_WIDGET_SELECTED,
    /**
     * `value` = 1 when this widget now holds the keyboard, 0 when it lost it.
     *
     * The MODEL owns focus even where the presentation has its own -- a CS2
     * window's rows are drawn components with no focus concept at all, and the
     * host routes keys at the model's focused widget. So an executor that
     * cannot see the model needs telling, or it draws every field identically
     * and a click on one reads as having done nothing. That symptom is exactly
     * what this was added for.
     *
     * An executor whose DOM controls own their own focus
     * may act on it to keep the two in step, or ignore it. Sent for every
     * widget kind, because MODELVIEW takes the focus too.
     */
    TORIRS_CHROME_CMD_WIDGET_FOCUS,

    /**
     * The option list of a dropdown, or the titles of a tab strip, is about to
     * be restated in full: `value` = how many follow.
     *
     * Restated as one value because these palettes are rebuilt wholesale
     * (every loc name in a search, every plugin in a manifest), and a DOM
     * select wants "here is the current list", not inferred insert/delete
     * operations.
     */
    /** `x` is 1 for lossless structured options, 0 for legacy label lists. */
    TORIRS_CHROME_CMD_WIDGET_OPTIONS,
    /**
     * One entry of the list just announced: `value` = its index. Legacy rows
     * use `text` as their label. Structured rows use `text` as the stable
     * value, `label` as presentation, `x` as enabled, and `detail` as the
     * human availability explanation.
     */
    TORIRS_CHROME_CMD_WIDGET_OPTION,

    /**
     * Which boolean art every checkbox and roster switch is to wear:
     * `value` = enum ToriRSChromeCheckStyle. `panel` and `widget` are -1.
     *
     * CHROME-WIDE, unlike everything else here, because the choice is: one
     * window whose rows disagreed about what a checkbox looks like would be a
     * worse bug than any this seam already prevents.
     *
     * Sent before any panel on the first Run, and again whenever it changes --
     * so an executor may store it and use it for every row it draws afterwards
     * rather than looking it up per widget. An executor that came up later is
     * told it as part of being caught up from nothing, which is why the shadow
     * carries it beside the panels.
     *
     * It is also a LAYOUT input, not only a palette one: the two arts are 17
     * and 18 wide (TORIRS_CHROME_M_BOX / _M_BOX_SQUARE), so an executor that
     * places its own controls has to re-place them when this arrives.
     */
    TORIRS_CHROME_CMD_CHECK_STYLE,

    /**
     * A CUSTOM well is now this many logical chrome pixels tall: `h`.
     *
     * The height rides WIDGET_ADD too, and used to ride only it, on the
     * reasoning that it was the widget's SHAPE and shape never changes after
     * an add. That stopped being true the moment a well could be resized in
     * place -- which it must be, because a list that grows a row is not a
     * different page and re-declaring one to say so is a visible flash. A
     * classification of "shape" against "state" is exactly the kind of thing
     * that silently stops holding; a resize with no command to carry it left
     * every web executor drawing the height the well was born with,
     * with the strip clipped or floating in dead space.
     *
     * Sent for CUSTOM only, and only on a change. An executor that lays out
     * from the display list never sees it and does not need to.
     */
    TORIRS_CHROME_CMD_WIDGET_HEIGHT,

    /* ---- the map editor's widgets (docs/MAPED_DESIGN.html #chrome) ---- */

    /**
     * A panel's mode: `value` = TORIRS_CHROME_PANEL_MODE_* flags (MODAL),
     * `x` = enum ToriRSChromeDock, `w` = the docked extent. Sent after
     * PANEL_OPEN whenever any of them is not the default, and on a change.
     * A presentation with one page shows a modal page over a veil; one that
     * lays out several panels docks them.
     */
    TORIRS_CHROME_CMD_PANEL_MODE,
    /**
     * An editor widget's numeric state (ToriRSChromeWidget ivalue/imin/imax/
     * istep): `value` = ivalue, `x` = imin, `y` = imax, `w` = istep, `h` = the
     * CODE caret column (iaux otherwise). Per kind:
     *   TREE        value = expander (enum ToriRSChromeTreeExpander)
     *   VLIST       value = selected row, x = first visible row, y = row count
     *   CODE        value = caret line, x = first visible line, y = line count,
     *               h = caret column
     *   ICONBUTTON  value = the skin slot it wears
     *   SLIDER      value, x = min, y = max, w = step
     */
    TORIRS_CHROME_CMD_WIDGET_VALUE,
    /**
     * VLIST/CODE: absolute row `value` now reads `text`. Only rows inside the
     * window are ever sent; a row with no text yet is simply not sent, and the
     * presentation draws it blank. For CODE it also drops that line's spans:
     * the WIDGET_SPANs that follow it restate them.
     */
    TORIRS_CHROME_CMD_WIDGET_ROW,
    /** CODE: line `value` colours bytes [`x`, `x` + `y`) in `color`. */
    TORIRS_CHROME_CMD_WIDGET_SPAN,
    /** GRAPH: the picture is restated in full, `value` items follow. */
    TORIRS_CHROME_CMD_WIDGET_GRAPH,
    /**
     * One GRAPH item, in order: `tab` = enum ToriRSChromeGraphItemKind,
     * `x`/`y`/`w`/`h` its box (a LINE runs from x,y to x+w,y+h; TEXT draws at
     * x with baseline y), `color`, `value` = its hit key, `label` = its text.
     */
    TORIRS_CHROME_CMD_WIDGET_GRAPH_ITEM,
    /**
     * `label` = the widget's hover text ("" none), `text` = the chord the
     * tooltip ends with ("" none of its own: a BUTTON or ICONBUTTON then ends
     * it with the chord its WIDGET_CHORD carries). A presentation shows
     * "text  [chord]", the chord as a keycap where it can draw one.
     */
    TORIRS_CHROME_CMD_WIDGET_TOOLTIP,
    /**
     * `label` = the chord a BUTTON wears as a keycap after its caption, or an
     * ICONBUTTON as a badge in its corner ("" none). The display spelling of
     * the hotkey table, already shortened to TORIRS_CHROME_CHORD_MAX; sent for
     * those two kinds only, and only on a change. The keycap's geometry and
     * ink are torirs_chrome_metrics.h's KEYCAP_* and BADGE_*, which the DOM
     * presentations read too.
     */
    TORIRS_CHROME_CMD_WIDGET_CHORD,
    /**
     * The page zoom, as a rational: `value` / `w` CSS pixels per chrome
     * pixel. The chrome's scale over the page's own density
     * (ToriRSChrome_SetPageScale): q / 4 device pixels per chrome pixel on a
     * page whose browser draws density / 100 device pixels per CSS pixel is
     * (q * 100) / (4 * density), reduced by the common factor of 100 and the
     * density -- so 5 / 4 is 1.25x on a 1x page, and Auto on a 2x page is
     * 8 / 8, no zoom, because the browser already doubled it. A property of
     * the whole chrome, like CHECK_STYLE: sent before any panel on the first
     * Run and again whenever the ratio changes; never while it is 1 and was.
     *
     * A presentation that lays itself out from the commands (the DOM) keeps
     * authoring in 1x chrome pixels and zooms by the ratio -- its fonts are
     * outlines, so it needs nothing else; its device pixels per chrome pixel
     * are its devicePixelRatio times the ratio. One that draws the display
     * list ignores it: the list is already in device pixels.
     *
     * `h` is the text-rendering mode (ToriRSChrome_SetTextSmooth): 0 bitmap
     * at whole scales, 1 smooth always -- the DOM uses the vector web fonts
     * at every scale then, not only at a fractional device scale. A change
     * of either the ratio or the mode resends the command.
     */
    TORIRS_CHROME_CMD_SCALE,
};

/**
 * One command. A flat POD, fixed size, no pointers — so it can be queued,
 * recorded, replayed, or serialised to a byte stream without a fixup pass.
 */
struct ToriRSChromeCmd
{
    /** enum ToriRSChromeCmdKind. */
    int kind;
    /** Panel handle. -1 on the sync markers. */
    int panel;
    /** Widget handle, or -1 for a panel-level command. */
    int widget;
    /** Which tab owns the widget; -1 = every tab. */
    int tab;
    /** Kind, index, count or flag, per the command. */
    int value;
    uint32_t color;
    int x;
    int y;
    int w;
    int h;
    /** ToriRSChromeWidget::serial on WIDGET_ADD, zero otherwise. */
    uint32_t serial;
    /**
     * WIDGET_ADD only: the handle of the row this one goes BEFORE. -1 appends.
     *
     * A handle rather than an ordinal on purpose. An index names a position in
     * whatever the presentation happens to hold at the instant it applies the
     * command, and two deltas in flight -- a remove and an add that cross a
     * snapshot, a transaction the transport retried -- disagree about what
     * position 3 was. A handle names the row itself, and every presentation
     * already keys its rows by handle, so no executor has to count.
     *
     * A presentation that does not (yet) have the named row appends, which is
     * also what an absent field means. That is exactly right for the in-order
     * snapshot walk, where each row's successor has not been created yet, and
     * it keeps a stream authored before this field a valid stream.
     */
    int before_widget;
    char label[TORIRS_CHROME_LABEL_MAX];
    char text[TORIRS_CHROME_TEXT_MAX];
    char detail[TORIRS_CHROME_TEXT_MAX];
};

/** What came back from a presentation the user touched. */
enum ToriRSChromeIntentKind
{
    /** A button, menu row or tab was clicked; a dropdown row was chosen. */
    TORIRS_CHROME_INTENT_ACTIVATE = 1,
    /**
     * A LISTROW's ACTION zone was used -- its settings affordance, not its
     * switch. Distinct from ACTIVATE because the two are the row's two
     * different outcomes, and an executor that could only report one of them
     * would have a list you can toggle but cannot open.
     */
    TORIRS_CHROME_INTENT_ACTION,
    /** A checkbox was toggled: `value` = its new state. */
    TORIRS_CHROME_INTENT_TOGGLE,
    /** A text field was edited: `text` = its whole new contents. */
    TORIRS_CHROME_INTENT_TEXT,
    /** A list choice was made: `value` = the index. */
    TORIRS_CHROME_INTENT_PICK,
    /** A tab was selected: `value` = the index. */
    TORIRS_CHROME_INTENT_TAB,
    /** The presentation was dismissed by its own chrome (a window's close box,
     *  a tab being shut). `widget` is -1; `panel` says which. */
    TORIRS_CHROME_INTENT_CLOSE,
    /** A CUSTOM well was released: `x`/`y` are content-local logical units. */
    TORIRS_CHROME_INTENT_CUSTOM_ACTIVATE,
    /**
     * A CUSTOM well was SECONDARY-clicked; `x`/`y` as above.
     *
     * Its own kind and not a flag on ACTIVATE, because every executor
     * switches on this enum and a flag on a kind is a field three of them
     * would forget to carry -- which is the same reason ACTION is not a flag
     * on ACTIVATE. @see TORIRS_PANEL_ACTION_MENU for what a well does with it.
     */
    TORIRS_CHROME_INTENT_CUSTOM_MENU,

    /* ---- the map editor's widgets ---- */

    /** A TREE row's expander was clicked: `value` = the new expander state. */
    TORIRS_CHROME_INTENT_EXPAND,
    /** A VLIST/CODE window scrolled: `value` = the first visible row. */
    TORIRS_CHROME_INTENT_SCROLL,
    /** A SLIDER was set: `value`. */
    TORIRS_CHROME_INTENT_VALUE,
    /** A docked panel's splitter was dragged: `panel`, `value` = its size. */
    TORIRS_CHROME_INTENT_SPLIT,
    /**
     * A CODE line was edited: `value` = the line, `x` = enum
     * ToriRSChromeEventKind (CODE_REPLACE / CODE_SPLIT / CODE_JOIN), `y` =
     * the column, `text` = the line's new text for a REPLACE.
     */
    TORIRS_CHROME_INTENT_CODE_EDIT,
    /**
     * A gesture over a GRAPH well: `value` = enum ToriRSChromeEventKind
     * (GRAPH_PRESS .. GRAPH_HOVER), `x`/`y` well-local logical units. The
     * model resolves the hit key from its own item list. `value` GRAPH_KEY
     * is a key on the focused well instead: `x` the key (a printable
     * character, or a negated enum ToriRSChromeKey), `y` the modifier bits
     * (1 Ctrl, 2 Shift, 4 Alt).
     */
    TORIRS_CHROME_INTENT_GRAPH,
    /** The wheel over a GRAPH well: `value` = the delta, `x`/`y` as above. */
    TORIRS_CHROME_INTENT_GRAPH_WHEEL,
    /**
     * A gesture frame over a GRAPH, MODELVIEW or VLIST/CODE the browser
     * hit-tested itself (its touch pairs, ctrl+wheel, Safari's
     * gesturechange): `value` = enum ToriRSChromeGestureKind, `x`/`y` the
     * gesture's centre in widget-local logical units, `text` the frame's
     * numbers "dx dy fingers scale_q16 radians_q16 phase" (decimal, logical
     * px). Applied through ToriRSChrome_GestureWidget, so the DOM's wells
     * pan, zoom and orbit by the very rules the canvas's do.
     */
    TORIRS_CHROME_INTENT_GESTURE,
};

/** The highest intent kind; executors fence what they accept against it. */
#define TORIRS_CHROME_INTENT_KIND_MAX TORIRS_CHROME_INTENT_GESTURE

/*
 * There was a CONFIRM here -- "the Ok beside the close box was used" -- and it
 * is gone with the button. Kept as a note rather than as a value, because a
 * kind nothing can raise is worse than an absent one: every executor still
 * switches on it, every recording still round-trips it, and the seam claims a
 * capability no presentation offers. A panel commits through its own Save row,
 * which is a widget and arrives as ACTIVATE like any other.
 */

/**
 * One thing a user did, addressed at the model.
 *
 * Idempotent by construction: every intent states a RESULT ("this is now
 * checked", "the text is now this") rather than an edit ("toggle it",
 * "insert a byte"). A duplicate delivery is then harmless, which matters
 * because the transports underneath this -- a message port, a socket, a
 * recording being replayed -- do not all promise exactly-once.
 */
struct ToriRSChromeIntent
{
    /** enum ToriRSChromeIntentKind. */
    int kind;
    int panel;
    int widget;
    int value;
    /** CUSTOM_ACTIVATE only: content-local logical coordinates. */
    int x;
    int y;
    /** CUSTOM_ACTIVATE only: semantic page/node identity from the frame that
     * received the pointer. Zero is the synchronous surface-model path. */
    uint32_t selection_generation;
    uint32_t widget_serial;
    char text[TORIRS_CHROME_TEXT_MAX];
};

/**
 * One complete raster for a CUSTOM semantic widget.
 *
 * Only WEB/BROWSER executors consume this. BUFFER composites the retained
 * primitives directly. `argb` is call-scoped: an
 * executor crossing to another thread must copy it before returning. The two
 * identities fence an asynchronous DOM update from a recycled handle.
 */
struct ToriRSChromeCustomFrame
{
    int panel;
    int widget;
    uint32_t selection_generation;
    uint32_t widget_serial;
    /** Bitmap/source pixels per logical unit, in thousandths. The browser
     * compositor applies its own device-pixel ratio afterwards. */
    int scale_milli;
    int width;
    int height;
    int stride;
    uint32_t const* argb;
};

/**
 * What a presentation has to implement.
 *
 * WEB/BROWSER rebuild the retained model as DOM controls. They cannot use the
 * display list -- an <input> cannot be reconstructed from rectangles -- so
 * the semantic command stream is the contract. BUFFER is an internal sink for
 * that stream because the same model already draws itself in the game canvas.
 *
 * None of these may block: the client's frame loop runs them, and an executor
 * that waits on a browser tab or a hung window stalls the game. One that
 * cannot keep up must drop, not delay.
 */
/**
 * One frame of a SURFACE page's pointer and keys, in the surface's own pixels.
 *
 * Field for field the platform's PlatformWindow_AuxInput, restated because ui/
 * does not include platform/; the SDL surface pins the two (and the editing
 * key values, enum ToriRSChromeKey) with static assertions. Edges (press,
 * release, wheel, typed text) are this frame's; the position is where the
 * pointer is.
 */
struct ToriRSChromeSurfaceInput
{
    int mouse_x;
    int mouse_y;
    int mouse_down;
    int mouse_up;
    int wheel;
    char text[32];
    int edit_key;
    int resized;
    int width;
    int height;
};

/** ARGB of a scene sprite. @return 0 when it has none yet. */
typedef int (*ToriRSChromeNative_Pixels)(
    void* user, int scene_id, uint32_t const** out_argb, int* out_w, int* out_h);

struct ToriRSChromeExec
{
    void* user;

    /**
     * Bring the presentation up. @return 0 when it cannot exist here -- no
     * browser support, a blocked page, a missing embedded engine.
     *
     * A false here is NOT an error: the host falls back to the buffer
     * executor and the user gets in-canvas chrome. That is the whole reason
     * every executor is optional.
     */
    int (*begin)(void* user);

    /** Consume one command. Called between SYNC_BEGIN and SYNC_END. */
    void (*apply)(void* user, struct ToriRSChromeCmd const* cmd);

    /** Take the presentation down. Must tolerate never having begun. */
    void (*end)(void* user);

    /**
     * Drain what the user did into `out`, at most `max`. @return how many were
     * written. 0 is the common case.
     *
     * WEB/BROWSER report everything here: their controls are foreign, so a
     * click on one is only ever an intent.
     */
    int (*poll)(void* user, struct ToriRSChromeIntent* out, int max);

    /**
     * Application-owned rail, independent of the page executor lifecycle.
     *
     * These callbacks are valid before begin() and after end(): end removes
     * the selected page controls, while the narrow rail must remain able to
     * select a plugin and expand the one shared shell. Snapshots and returned
     * intents are fixed-size copies; no plugin-owned pointer crosses here.
     */
    int (*rail_sync)(
        void* user, struct ToriRSChromeRailSnapshot const* snapshot);
    int (*rail_icon)(void* user, struct ToriRSChromeRailIcon const* icon);
    int (*rail_poll)(void* user, struct ToriRSChromeRailIntent* out, int max);
    /** This rail draws ITEM entries and reports PRESS. Without it the snapshot
     *  has none. */
    int rail_items;

    /** Optional web-canvas sink for a complete dirty custom-region frame.
     * Called only after the batch containing its WIDGET_ADD has ended. */
    int (*custom_present)(
        void* user, struct ToriRSChromeCustomFrame const* frame);

    /**
     * Consume an executor-side loss request.
     *
     * A bounded transport that could not deliver one atomic transaction sets
     * this latch. Sync checks it before the next drain and responds with one
     * full snapshot, rather than applying later deltas to a stale DOM.
     */
    int (*take_snapshot_request)(void* user);

    /** Same loss contract for the independently retained rail and icons. */
    int (*take_rail_snapshot_request)(void* user);

    /**
     * SURFACE pages: the internal BUFFER page, drawn somewhere other than the
     * game canvas.
     *
     * The page stays BUFFER's -- ToriRSChrome's own retained panel, laid out
     * and hit-tested by the model and drawn from its display list -- but the
     * App lays it out to fill this surface, rasterises it there, and feeds it
     * the surface's input instead of the canvas's. The SDL desktop without a
     * browser uses it for the page beside its rail and for the page's pop-out
     * window (ui/torirs_chrome_surface_sdl.c). NULL on every other executor.
     *
     * surface_size: the page's surface in pixels; 0 while it has none.
     * surface_input: that surface's input since the last call; 0 for none.
     * surface_present: the page's picture, `width` x `height` ARGB, copied.
     */
    int (*surface_size)(void* user, int* out_w, int* out_h);
    int (*surface_input)(void* user, struct ToriRSChromeSurfaceInput* out);
    void (*surface_present)(void* user, uint32_t const* argb, int width, int height);

    /**
     * Instead of surface_present: the page's display list itself, at the
     * chrome scale `q`, for a presentation that paints it natively (the chrome
     * protocol, ui/torirs_chrome_exec_native.c). `pixels` answers the image
     * behind a prim's sprite_scene_id. Everything is copied before it returns.
     */
    void (*surface_prims)(
        void* user, struct ToriRSChromePrim const* prims, int count, int width, int height, int q,
        ToriRSChromeNative_Pixels pixels, void* pixels_user);
    /** Has the surface lost its picture, though the page did not move? */
    int (*surface_stale)(void* user);
};

/**
 * What the executor was last told for nodes named by queued changes.
 *
 * This is not searched per frame. The retained model supplies exact node and
 * property records; these constant-size shadows only collapse net-zero setter
 * bursts and fence recycled identities. A newly bound executor gets a one-time
 * full snapshot.
 */
struct ToriRSChromeShadowWidget
{
    int live;
    /** ToriRSChromeWidget::serial, so a RECYCLED handle is seen as a different
     *  widget rather than as the same one unchanged. Comparing kind and panel
     *  is not enough: a rebuilt panel commonly puts the same kind back on the
     *  same panel under the same handle, in a different row. */
    int serial;
    uint32_t intent_serial;
    int kind;
    int panel;
    int tab;
    int hidden;
    int checked;
    int selected;
    int option_count;
    /** Hash of the bounded option strings last delivered to this executor. */
    uint64_t options_hash;
    /** Does the model's focus rest here? Shadowed like any other property so
     *  a focus change is one command rather than a re-declaration. */
    int focused;
    /** A CUSTOM well's height in the LOGICAL units the command carries, so the
     *  comparison is against what the executor was actually told rather than
     *  against a scaled value that rounds differently. */
    int view_h;
    uint32_t color;
    char label[TORIRS_CHROME_LABEL_MAX];
    char text[TORIRS_CHROME_INPUT_MAX];
    /** Mount of the owning panel for which this shadow is valid. */
    uint32_t panel_mount;
    /** The editor widgets: hash of the WIDGET_VALUE last sent, the rows_rev
     *  last restated, and the tooltip -- each with a "never sent" flag. */
    int ext_known;
    uint64_t ext_hash;
    int rows_known;
    uint32_t rows_rev;
    char tooltip[TORIRS_CHROME_LABEL_MAX];
    /** The tooltip's own chord and the BUTTON/ICONBUTTON chord, as last sent.
     *  "" is what a fresh shadow holds, so a widget with none is told none. */
    char tooltip_chord[TORIRS_CHROME_CHORD_MAX];
    char chord[TORIRS_CHROME_CHORD_MAX];
};

struct ToriRSChromeShadowPanel
{
    int live;
    int style;
    int x;
    int y;
    int w;
    int h;
    int active_tab;
    /** Advanced on every PANEL_OPEN; closing a panel invalidates rows in O(1). */
    uint32_t mount;
    char title[TORIRS_CHROME_LABEL_MAX];
    /** PANEL_MODE as last sent: flags, dock, dock size. */
    int mode_known;
    int mode_flags;
    int dock;
    int dock_size;
};

struct ToriRSChromeSync
{
    struct ToriRSChromeExec exec;
    /** begin() has been called and succeeded. Zero disables the whole path. */
    int live;
    /** Sync has never run against this executor, so everything is new. */
    int primed;
    /**
     * The next transaction restates a NEW page, so its SYNC_BEGIN says so.
     *
     * Set by Invalidate and cleared by the Run that reports it, which is what
     * makes the announcement survive an invalidation on a frame where nothing
     * else moved -- the flag waits for a transaction rather than needing one
     * to exist at the moment the page changed.
     */
    int restate;
    /** Set only by a successful full snapshot in the immediately preceding
     * Run. Consumers use it to restate separately retained bitmap payloads. */
    int last_run_restate;
    /**
     * WHICH page the pending restatement is of, reported beside the flag.
     *
     * The identity has to travel with the page for the same reason the
     * boundary does. An executor that learned the new identity from the rail
     * instead stamped the snapshot with the identity of the page it had just
     * discarded -- and then, when the rail did arrive, saw a generation it had
     * never been told about, concluded the page had changed again, and closed
     * the snapshot it had only just mounted.
     *
     * 0 means "no identity stated", which is what a fresh binding reports:
     * there is no page being replaced, so an executor keeps whatever fallback
     * it uses for a first transaction.
     */
    uint32_t page_epoch;
    /**
     * The checkbox style this executor was last told about.
     *
     * Seeded to -1 by Init rather than to TICK, so the first Run states the
     * style even when the model is sitting at the default: an executor that
     * was never told cannot know, and "it happens to match the value the
     * shadow was zeroed to" is not being told.
     */
    int check_style;
    /**
     * The page zoom this executor holds, as the rational SCALE last carried
     * (`scale_value` / `scale_den`).
     *
     * Seeded to 4 / 4 -- no zoom -- by Init, UNLIKE `check_style`: no zoom is
     * what a presentation that was never told draws at, so a chrome whose
     * page needs none (1x on a 1x page, or 2x on a 2x one: @see
     * ToriRSChrome_SetPageScale) sends no SCALE at all and its stream is the
     * one it always was. Compared as a ratio, so 8 / 8 is the seed too.
     * Neither a page boundary (Invalidate) nor a full catch-up over a lost
     * journal reseeds it: the binding is the same executor, and it holds the
     * zoom it was last told (the DOM keeps it across page snapshots for
     * exactly this).
     */
    int scale_value;
    int scale_den;
    /** The text-rendering mode SCALE last carried as `h` (seeded 0, bitmap
     *  at whole scales, like the zoom). */
    int scale_text;
    /** Commands emitted since Init, for tests and for a "did anything move"
     *  probe that costs nothing to keep. */
    int cmd_count;
    /** Monotonic panel-mount identity used to invalidate a closed subtree in O(1). */
    uint32_t next_panel_mount;
    /**
     * Actual journal-record inspections since Init, for efficiency tests.
     * A non-empty drain currently makes one validation pass and five fixed
     * protocol-order passes; idle runs add zero. This deliberately counts
     * every pass rather than presenting semantic-record count as work done.
     */
    uint32_t change_visit_count;
    /** Transient lazy-transaction state, non-zero only inside Run. */
    int transaction_open;
    int transaction_restate;
    /** The shadow: TORIRS_CHROME_MAX_PANELS and TORIRS_CHROME_MAX_WIDGETS
     *  entries (1.9 MB), made by the first ToriRSChromeSync_Init -- the window
     *  being shown -- and kept across rebinds; ToriRSChromeSync_Shutdown or
     *  ToriRSChromeSync_Free gives them back. A window never shown has none. */
    struct ToriRSChromeShadowPanel* panels;
    struct ToriRSChromeShadowWidget* widgets;
};

/* ---- driving an executor ------------------------------------------------- */

/**
 * Bind `exec` and bring it up. @return 1 when it came up, 0 when it declined.
 *
 * A 0 leaves the sync inert -- every later Run is a no-op -- so a caller that
 * wants a fallback checks this once and binds the buffer executor instead.
 */
int
ToriRSChromeSync_Init(struct ToriRSChromeSync* sync, struct ToriRSChromeExec const* exec);

/** Take the executor down and forget the shadow. Safe on an inert sync. */
void
ToriRSChromeSync_Shutdown(struct ToriRSChromeSync* sync);

/** The owner's teardown: frees the shadow without ending the binding (the
 *  executor may already be gone). Accepts a sync never initialised. */
void
ToriRSChromeSync_Free(struct ToriRSChromeSync* sync);

/**
 * Drain retained changes recorded by `ui` since the previous call.
 *
 * Ordinary runs visit only changed nodes; they never scan the tree or shadow.
 * A first bind, explicit invalidation, or lost/overflowed queue emits one full
 * snapshot and then returns to queue draining.
 * @return how many commands were emitted; 0 means nothing moved.
 */
int
ToriRSChromeSync_Run(struct ToriRSChromeSync* sync, struct ToriRSChrome* ui);

/**
 * Forget the delivered shadow WITHOUT taking the executor down, and mark the
 * next Run as one authoritative restatement.
 *
 * A page-retaining executor drops its DOM when the shared shell's selection
 * moves. Queued property commands assume their panel/widget roots still exist,
 * so they cannot rebuild that discarded page even when the next page happens
 * to use similar handles. Invalidation makes the next Run walk the model once,
 * emit every root and property, and stamp the transaction with `page_epoch`.
 *
 * So this is called by whoever CHANGES the selection, not by the executor that
 * reacted to it -- the delivered shadow is the application's, and the executor
 * cannot reach it. Cheap and idempotent: it marks a restatement; it does not
 * talk to the executor immediately.
 */
void
ToriRSChromeSync_Invalidate(struct ToriRSChromeSync* sync, uint32_t page_epoch);

/**
 * Drain the executor's intents and apply them to `ui`.
 * @return how many were applied.
 */
int
ToriRSChromeSync_Pump(struct ToriRSChromeSync* sync, struct ToriRSChrome* ui);

/**
 * Apply one intent to the model, as if the in-canvas chrome had been used.
 * @return 1 when it changed something.
 *
 * Public because a host may receive intents by a route this module does not
 * own -- off the command bus, out of a recording, from a message port -- and
 * all of them have to land on the model the same way.
 */
int
ToriRSChromeIntent_Apply(struct ToriRSChrome* ui, struct ToriRSChromeIntent const* intent);

/* ---- the executors ------------------------------------------------------- */

/**
 * The default, on every platform: the in-canvas prim path.
 *
 * Its vtable is empty: the model already draws itself through
 * ToriRSChrome_Build/Prims. Sync acknowledges its queue without constructing a
 * command transaction; a later WEB/BROWSER bind catches up by full snapshot.
 */
struct ToriRSChromeExec
ToriRSChromeExec_Buffer(void);

/**
 * Build the vtable for WEB/BROWSER, or the internal buffer fallback when this
 * build cannot. `kind == -1` chooses the supported web executor for this lane.
 *
 * WEB and BROWSER are optional at build time. No SDL, GDI, Android or generic
 * PLATFORM kind is accepted here, and BUFFER is never a public selection;
 * BUFFER is solely the safe in-canvas result when the requested web transport
 * is absent. `out_kind` reports what was actually produced.
 */
struct ToriRSChromeExec
ToriRSChromeExec_ForKind(int kind, void* platform, int* out_kind);

#if defined(TORIRS_CHROME_EXEC_BROWSER_AVAILABLE)
/* ---- attached local-bundle browser executor ---------------------------- */

/** One shared local DOM bundle in WebView2 (win64) or MSHTML (XP). */
struct ToriRSChromeExec
ToriRSChromeExec_Browser(void* platform);

/** Release what the shared browser executor still holds (its last page
 *  description). Exit only: a later ToriRSChromeExec_Browser starts afresh. */
void
ToriRSChromeExec_BrowserShutdown(void);
#endif

#if defined(TORIRS_CHROME_SURFACE_SDL)
/* ---- the SDL desktop's native rail and surface page --------------------- */

/**
 * BUFFER's page on a SURFACE, plus a rail drawn in the SDL chrome strip: the
 * plugin chrome of an SDL desktop with no embedded browser. Not a kind of its
 * own -- the bound kind stays TORIRS_CHROME_EXEC_BUFFER. main.c substitutes it
 * for the plain BUFFER vtable.
 */
struct ToriRSChromeExec
ToriRSChromeExec_SdlSurface(void* platform);

/** Release the page picture it keeps for repaints. Exit only. */
void
ToriRSChromeExec_SdlSurfaceShutdown(void);
#endif

#if defined(TORIRS_CHROME_EXEC_WEB_AVAILABLE)
/* ---- the Emscripten page-DOM executor (ui/torirs_chrome_exec_web.c) ------- */

/** Real DOM controls, built by the page from the command stream. Takes no
 *  platform handle: the page it talks to is a global, not a window this owns. */
struct ToriRSChromeExec
ToriRSChromeExec_Web(void);
#endif

/**
 * A test double: records every command and replays queued intents.
 *
 * Not conditionally compiled. It is the only executor that can assert on what
 * the seam actually emitted, so it is what the sync tests drive, and a
 * recording of a real session is what a web executor gets developed
 * against before it has a window to draw into.
 */
#define TORIRS_CHROME_RECORD_MAX 512

struct ToriRSChromeRecorder
{
    struct ToriRSChromeCmd cmds[TORIRS_CHROME_RECORD_MAX];
    int count;
    /** Set when the recorder filled up; the cmds array holds the first
     *  TORIRS_CHROME_RECORD_MAX and `count` stops there. */
    int overflow;
    int begun;
    /** Intents to hand back on the next poll, queued by a test. */
    struct ToriRSChromeIntent pending[32];
    int pending_count;
    /** Made to fail begin(), to exercise the fallback path. */
    int refuse;
};

void
ToriRSChromeRecorder_Init(struct ToriRSChromeRecorder* rec);

struct ToriRSChromeExec
ToriRSChromeExec_Recorder(struct ToriRSChromeRecorder* rec);

/** Queue an intent for the recorder's next poll. */
void
ToriRSChromeRecorder_PushIntent(
    struct ToriRSChromeRecorder* rec, struct ToriRSChromeIntent const* intent);

/** @return how many recorded commands are of `kind`. */
int
ToriRSChromeRecorder_CountKind(struct ToriRSChromeRecorder const* rec, int kind);

/** @return the first recorded command of `kind` naming `widget`, or NULL. */
struct ToriRSChromeCmd const*
ToriRSChromeRecorder_Find(struct ToriRSChromeRecorder const* rec, int kind, int widget);

#endif
