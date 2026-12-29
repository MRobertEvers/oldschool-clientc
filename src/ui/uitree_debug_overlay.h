#ifndef SRC_UITREE_DEBUG_OVERLAY_H
#define SRC_UITREE_DEBUG_OVERLAY_H

/*
 * ToriRSChrome — the developer debug overlay's widget model and display list.
 *
 * This is client chrome, not content: it has no counterpart in the server
 * tree, the same way uitree_minimenu.c and uitree_hovertext.c are chrome. It
 * carries no game-facing strings, ids or config-shaped constants — every
 * string is caller-supplied and every widget is addressed by a handle this
 * module hands back.
 *
 * RETAINED, not immediate. The overlay's cost is dominated by text
 * measurement and layout, and both change only when the app changes a widget
 * — not once per frame. So the model persists, mutators compare-then-set, and
 * ToriRSChrome_Build is a no-op on a frame where nothing moved. The display list
 * it produces is a flat array of ToriRSChromePrim that the emit layer hands to the
 * renderer by pointer: on a clean frame the whole overlay costs one pointer
 * copy. An immediate-mode overlay would re-measure every label every frame,
 * which is exactly the work this avoids. See src/ui/README_DEBUG_OVERLAY.md.
 *
 * DAMAGE RECTANGLES, the XP-era half. Structural mutations dirty their panel
 * and Build unions its *old* and *new* bounds. Fixed-layout value, focus and
 * colour mutations instead bubble paint dirtiness from their exact row. The
 * result is the invalid region in the classic WM_PAINT sense — the smallest
 * box that has to be repainted for the frame to be correct. Callers that can
 * present a partial frame (or want to skip presenting at all) read it; callers
 * that always repaint the whole canvas can ignore it and still get the skip.
 *
 * NO DEPENDENCIES. The whole module is this header, one .c, and two generated
 * metrics headers -- uitree_debug_font_metrics.h (the game faces) and
 * uitree_ui_font_metrics.h (the vendored UI faces) -- which are `static
 * const` tables and nothing
 * else, no includes of their own. It measures its own text from those tables, so
 * it does not link a font implementation, a renderer, a scene, or the rest of
 * ui/. Outside the C library (<string.h>, <stdint.h>) it depends on nothing.
 * The colour picker keeps that true the same way the fonts do: the HSL16
 * palette is arithmetic over a baked gamma ramp rather than a call into the
 * rasteriser's table, so a swatch is drawable before anything has initialised
 * a renderer. See ToriRSChrome_Hsl16ToRgb.
 * That is what baking the fonts bought: layout needs glyph advances, and
 * advances that are compiled in need no cache, no decoder and no init.
 *
 * No allocation either: struct ToriRSChrome is a fixed-size POD — a couple of
 * hundred KB at the capacities above, so heap or static, never a stack local.
 * Nothing here calls malloc, so it is safe to bring up before any cache is open
 * and cheap to tear down.
 *
 * The one thing it does not do is rasterise. Primitives name a font *slot*,
 * not a font; whoever draws them maps the two slots onto the baked
 * struct ToriDraw_Font it registered (src/engine/torirs_debug_font_baked.h).
 * Both files come out of the same fontbake run over the same archives, so the
 * advances laid out here and the glyphs drawn there cannot disagree.
 */

#include <stddef.h>
#include <stdint.h>

/*
 * Capacities.
 *
 * Sized for the widest consumer rather than the average one: a plugin window
 * hosting a tab per plugin, each with its own settings rows, is a different
 * order of magnitude from the four-row developer readout this started as. They
 * are per-INSTANCE and the instance is a POD, so the cost is one fixed block
 * per chrome rather than growth over a session -- which is the property worth
 * keeping, not the smallness of any particular number.
 *
 * Scrolling is what lets MAX_PRIMS stay far below MAX_WIDGETS: a panel only
 * ever emits the rows inside its own view, so a 40-row tab costs the same
 * display list as the 12 rows of it you can see.
 *
 * 64 / 4,096 / 16,384 since the map editor (docs/MAPED_DESIGN.html #chrome):
 * 24 / 384 / 1,536 were sized for one plugin pane, and an editor with a
 * catalog, an inspector, a tree and a console is an order of magnitude more.
 * Lists that could be tens of thousands of rows do NOT spend widgets per row
 * -- that is what TORIRS_CHROME_W_VLIST is for -- so these stay compile-time
 * constants of a fixed-size POD (a few MB: heap or static, never a stack
 * local in anything but a test's main).
 */
/** Panels the overlay can hold at once. */
#define TORIRS_CHROME_MAX_PANELS 64
/** Widgets across all panels. */
#define TORIRS_CHROME_MAX_WIDGETS 4096
/** Primitives in the display list. Build stops early and sets `overflow`. */
#define TORIRS_CHROME_MAX_PRIMS 16384
/**
 * Semantic changes retained until the bound chrome executor consumes them.
 *
 * One refresh entry is coalesced per live panel/widget identity, so ordinary
 * setter bursts use at most MAX_PANELS + MAX_WIDGETS entries. The extra room
 * covers remove/re-add churn before the next executor tick. Exhaustion is not
 * silent: `change_lost` asks the executor seam for one full catch-up snapshot.
 */
#define TORIRS_CHROME_MAX_CHANGES 8192
/**
 * Bytes of wrapped-line scratch one build may hand out. @see
 * ToriRSChrome::wrap_pool.
 *
 * A multiline field costs at most its whole value plus one terminator per
 * visible line -- about 208 bytes at TORIRS_CHROME_INPUT_MAX -- and only for
 * the lines actually on screen, so this is room for ten of them at once on one
 * page. A settings page with more than that draws the first ten and raises
 * `overflow`, which is the same answer running out of prims gives.
 *
 * 32 KiB since the map editor: a CODE view copies its gutter numbers and its
 * highlighted runs here too, and 48 visible source lines of up to 191 bytes
 * each are most of it.
 */
#define TORIRS_CHROME_WRAP_POOL 32768
/** Label / title bytes, including the terminator. */
#define TORIRS_CHROME_LABEL_MAX 64
/**
 * Bytes of one chord's display spelling, terminator included -- the keycap a
 * BUTTON wears, an ICONBUTTON's badge, the keycap a tooltip ends with
 * (docs/MAPED_HOTKEYS.md; the workbench design's section 15).
 *
 * 24, which holds both chords of an action in the word spelling --
 * Ctrl+Shift+Z, a middle dot, Ctrl+Y is 22 bytes of UTF-8 -- and anything the
 * hotkey table spells for one. Longer is cut like any label, and logged like
 * one.
 */
#define TORIRS_CHROME_CHORD_MAX 24
/**
 * Truncation records the host has not drained yet
 * (ToriRSChrome_TakeTruncation). A ring: one more than this overwrites the
 * oldest and counts it as dropped, because the newest cut is the one the
 * person who just opened a panel is looking at.
 */
#define TORIRS_CHROME_TRUNCATION_RING 16
/** Bytes of the cut string a truncation record keeps, for the console line. */
#define TORIRS_CHROME_TRUNCATION_HEAD 40
/**
 * Text-input content bytes, including the terminator.
 *
 * 192, which is TORIRS_PLUGIN_CONFIG_VALUE_MAX -- the store these fields edit.
 * It was 64, and a plugin key longer than 63 bytes was silently truncated on
 * its way INTO the panel, so opening the settings page and pressing Save
 * shortened the value. A multiline field makes that unmissable rather than
 * merely wrong: the ground-items highlight list the reference ships is a
 * comma-separated run of item names, and 63 bytes is about four of them.
 *
 * The cost is one flat block per widget slot, in the model and in the sync's
 * shadow -- the same trade every other fixed-size field here makes.
 */
#define TORIRS_CHROME_INPUT_MAX 192

/**
 * Maximum entries in any option-bearing chrome widget.
 *
 * This is the protocol limit too: native, WEB and BROWSER all accept exactly
 * this many entries, so a model cannot describe a list one presenter silently
 * truncates. Legacy borrowed lists clamp to this prefix at construction and
 * update time. The lossless structured pool below is deliberately smaller and
 * shared by the complete selected page.
 */
#define TORIRS_CHROME_OPTION_MAX 512

/**
 * Borrowed option entries retained across the complete chrome instance.
 * Replacement/removal returns its old entries to this budget. Together with
 * the fixed panel/widget commands and the structured pool, this ceiling keeps
 * every legal full snapshot below the web protocol's atomic batch limit.
 */
#define TORIRS_CHROME_LEGACY_OPTIONS_TOTAL_MAX 4096

/** Lossless semantic options are bounded across the one selected page. */
#define TORIRS_CHROME_SELECT_OPTIONS_MAX 128
#define TORIRS_CHROME_SELECT_VALUE_MAX TORIRS_CHROME_INPUT_MAX
#define TORIRS_CHROME_SELECT_DETAIL_MAX TORIRS_CHROME_INPUT_MAX

/* ---- the editor widgets' shared pools ------------------------------------
 *
 * The widgets added for the map editor (TREE, VLIST, CODE, GRAPH, ...) keep
 * the module's two rules: no allocation, and nothing borrowed past the frame.
 * Their variable-length parts therefore live in fixed pools shared by the
 * whole instance rather than in a block per widget slot -- 4,096 slots each
 * carrying a 32-row window would be most of a megabyte nobody uses.
 */
/** Visible-row slots across every VLIST and CODE widget. A widget reserves
 *  `rows` contiguous slots at add time; removing it returns them. */
#define TORIRS_CHROME_VROW_POOL 512
/** Most rows one VLIST/CODE window shows at once. */
#define TORIRS_CHROME_VROW_WINDOW_MAX 48
/** Highlight spans across every CODE widget's visible lines. */
#define TORIRS_CHROME_SPAN_POOL 1024
/** Drawn items (rect, line, text) across every GRAPH well. */
#define TORIRS_CHROME_GRAPH_ITEMS_MAX 4096
/** Bytes of one graph item's caption, terminator included. */
#define TORIRS_CHROME_GRAPH_TEXT_MAX 32
/** Pointer and edit events (GRAPH gestures, CODE edits) awaiting the host. */
#define TORIRS_CHROME_EVENT_MAX 64
/** Hover time before a widget's tooltip shows, in the host's milliseconds. */
#define TORIRS_CHROME_TOOLTIP_DELAY_MS 500

/** Call-scoped input copied by DropdownStructured/SetStructuredOptions. */
struct ToriRSChromeSelectOptionInput
{
    char const* value;
    char const* label;
    int enabled;
    char const* detail;
};

/** Pointer-free retained form owned by ToriRSChrome. */
struct ToriRSChromeSelectOption
{
    char value[TORIRS_CHROME_SELECT_VALUE_MAX];
    char label[TORIRS_CHROME_LABEL_MAX];
    char detail[TORIRS_CHROME_SELECT_DETAIL_MAX];
    int enabled;
};

/**
 * Which baked font a primitive draws in. The overlay never names a font id:
 * whoever draws the display list maps these two slots onto whatever scene ids
 * it registered the baked fonts under (src/engine/torirs_debug_font_baked.h).
 */
enum ToriRSChromeFontSlot
{
    /** The small debug face: body text, labels, input contents. */
    TORIRS_CHROME_FONT_SMALL = 0,
    /** The menu face: panel titles and menu rows, matching the minimenu. */
    TORIRS_CHROME_FONT_MENU = 1,
    /**
     * The game's plain body face (p12), the bold menu face's twin.
     *
     * Same line box as MENU, so swapping a row between the two reflows
     * nothing -- which is the point: it lets a skin choose plain-vs-bold per
     * row without the layout moving underneath it.
     */
    TORIRS_CHROME_FONT_BODY = 2,
    /*
     * The UI faces (2026-11-09): vendored outline fonts, not the game's
     * bitmaps (src/engine/fonts/vendor/; docs/archive/2026-11/CHROME_SCALE.md "The UI
     * faces"). They have no baked tier: the drawer rasterises them at every
     * scale, whole ones included (torirs_chrome_bake.c), and their metrics
     * are arithmetic over src/ui/uitree_ui_font_metrics.h. Appended, so the
     * three game faces above keep their values. A theme names them
     * (ToriRSChromeTheme::font_row and its siblings); nothing draws in one
     * unless a theme does.
     */
    /** Inter Regular at 13 px: rows, labels, field contents. */
    TORIRS_CHROME_FONT_UI = 3,
    /** Inter Regular at 11 px: keycaps, badges, tooltips, captions. */
    TORIRS_CHROME_FONT_UI_SMALL = 4,
    /** Inter SemiBold at 13 px, UI's line box: panel titles. */
    TORIRS_CHROME_FONT_UI_BOLD = 5,
    /** JetBrains Mono Regular at 12 px: source text. */
    TORIRS_CHROME_FONT_UI_MONO = 6,
    /** The icon face at 16 px: one Lucide icon per printable ASCII code
     *  (src/ui/torirs_chrome_icons.h names them). */
    TORIRS_CHROME_FONT_ICON = 7,
    TORIRS_CHROME_FONT_SLOT_COUNT = 8
};

/** The game's own faces, the first slots: the ones with a baked bitmap tier
 *  and a synthesized vector twin. Every slot from here up is a UI face. */
#define TORIRS_CHROME_FONT_GAME_COUNT 3

/**
 * The baked TIERS: the integer densities a face or a skin slot exists at. 1 is
 * the baked fonts' native size; fontbake wrote Small/Body/Menu at @2 and @3
 * (src/engine/torirs_debug_font_baked.h), and those are pixel art the chrome
 * draws unchanged at exactly that density.
 *
 * Not the chrome's SCALE any more (workbench step 6.0b, design section 2 "R1
 * in full"). The scale is a rational in quarter units -- see
 * TORIRS_CHROME_SCALE_Q_* below -- and a tier is what the scale reads its
 * bitmaps from: `ToriRSChrome_ScaleTier(q)`, the nearest tier at or above.
 * At q = 4, 8 and 12 the scale IS a tier and every number and pixel is the
 * one the integer chrome always produced.
 */
#define TORIRS_CHROME_SCALE_MIN 1
#define TORIRS_CHROME_SCALE_MAX 3

/**
 * The chrome scale, in QUARTERS of a device pixel per chrome pixel: 4 is 1x,
 * 5 is 1.25x, 6 is 1.5x, 7 is 1.75x, 8 is 2x, 10 is 2.5x, 12 is 3x -- the
 * device pixel ratios a display actually reports, rather than the integer
 * ladder a 1.5x laptop had to be rounded onto.
 *
 * Layout stays in 1x chrome pixels. Every METRIC (a row height, a gap, a pad,
 * the label column, the scrollbar, a tab, the frame rail) is converted to
 * device pixels once, through ToriRSChrome_ScalePx, and positions are sums of
 * converted metrics -- never a converted sum. That is what keeps a column of
 * rows on one device-pixel grid at 1.5x: every row is ScalePx(18) = 27 tall,
 * never 27 and 26 on neighbours.
 *
 * Text and art at a fractional scale do not come from stretching a tier: the
 * glyphs are rasterised from the synthesized vector face (made from the 1x
 * masks) with vertical hinting, and a skin slot is area-averaged DOWN from
 * the nearest tier at or above. Both are built
 * once per scale (torirs_chrome_bake.h), never per frame.
 *
 * The upper bound is the largest tier: a scale above it would have to be drawn
 * UP from a bitmap, which is the speckling this whole scheme exists to avoid.
 */
#define TORIRS_CHROME_SCALE_Q_ONE 4
#define TORIRS_CHROME_SCALE_Q_MIN (TORIRS_CHROME_SCALE_MIN * TORIRS_CHROME_SCALE_Q_ONE)
#define TORIRS_CHROME_SCALE_Q_MAX (TORIRS_CHROME_SCALE_MAX * TORIRS_CHROME_SCALE_Q_ONE)

/**
 * `px` chrome pixels at scale `q`, in device pixels: px * q / 4 rounded to the
 * nearest, halves away from zero, so ScalePx(q, -a) == -ScalePx(q, a).
 *
 * THE rounding function. Every chrome metric goes through it exactly once, and
 * so must every presentation that lays itself out beside the chrome (the
 * editor's panels, its dock, the bake) -- two roundings of one metric are two
 * grids. At q a multiple of 4 it is the plain integer multiply.
 */
int
ToriRSChrome_ScalePx(int q, int px);

/**
 * Device pixels back to chrome pixels: the chrome cell `device_px` falls in,
 * i.e. the largest c with ScalePx(q, c) <= device_px.
 *
 * At q a multiple of 4 this is exactly `device_px / (q / 4)` -- C's
 * truncating division, which is what every pointer mapping did before -- so a
 * negative coordinate (a point left of a region) maps the way it always did.
 */
int
ToriRSChrome_UnscalePx(int q, int device_px);

/** The nearest baked tier at or above scale `q`: ceil(q / 4). */
int
ToriRSChrome_ScaleTier(int q);

/** Pixel width of a NUL-terminated string in `font_slot` at integer `scale`.
 *  Exactly ToriRSChrome_MeasureTextQ(font_slot, 4 * scale, text). */
int
ToriRSChrome_MeasureText(int font_slot, int scale, char const* text);

/** Baseline offset from the top of a line box (the font's ascent). */
int
ToriRSChrome_FontLineHeight(int font_slot, int scale);

/** Row pitch for `font_slot` (the tallest glyph's bottom edge). */
int
ToriRSChrome_FontLineBox(int font_slot, int scale);

/**
 * Pixel width of a NUL-terminated string in `font_slot` at scale `q`, from the
 * per-glyph advance table of that scale. Plain bytes only -- no markup tokens.
 *
 * At a tier (q = 4, 8, 12) the table is the bake's; between tiers every
 * glyph's 1x advance is converted with ToriRSChrome_ScalePx on its own, which
 * is exactly the advance the glyph atlas for that scale carries
 * (torirs_chrome_bake.c builds it with the same call), so text measures to
 * the width it paints at.
 *
 * A UI face (TORIRS_CHROME_FONT_UI and up) has no tier: at every scale its
 * advance is round(units * em_px * q / (units_per_em * 4)), halves up, from
 * the font units in uitree_ui_font_metrics.h -- one rounding, at the scale it
 * is drawn at -- and the bake steps its atlas with this very number.
 */
int
ToriRSChrome_MeasureTextQ(int font_slot, int q, char const* text);

/** One byte's advance at scale `q`: the entry MeasureTextQ sums. */
int
ToriRSChrome_GlyphAdvanceQ(int font_slot, int q, unsigned char c);

/** Frees the per-(face, scale) advance tables made the first time each was
 *  measured at. At exit, after the last chrome is gone. */
void
ToriRSChrome_AdvanceTablesFree(void);

/** Ascent at scale `q`: ScalePx of the 1x ascent, so the baseline is a whole
 *  device row the hinted glyphs are snapped to. */
int
ToriRSChrome_FontLineHeightQ(int font_slot, int q);

/** Line box at scale `q`: ScalePx of the 1x line box. */
int
ToriRSChrome_FontLineBoxQ(int font_slot, int q);

/**
 * The em of a UI face in 1x chrome pixels (13 for TORIRS_CHROME_FONT_UI): the
 * outline is drawn at this times q / 4 device pixels per em. 0 for a game
 * face, which is a bitmap and has no em to scale.
 *
 * With the two below it is what a drawer needs to rasterise a UI slot so its
 * glyphs fit the advances ToriRSChrome_GlyphAdvanceQ measures; the model
 * itself still links no font.
 */
int
ToriRSChrome_FontEmPx(int font_slot);

/** Font units per em of a UI face's file (uitree_ui_font_metrics.h); 0 for a
 *  game face. A drawer checks it against the file it rasterises. */
int
ToriRSChrome_FontUnitsPerEm(int font_slot);

/**
 * The advance of byte `c` in a UI face, in font units, as GlyphAdvanceQ
 * converts it: the face's own advance for a byte the atlas has a glyph slot
 * for (the face's MISSING_ADVANCE where it has no outline for it), and a
 * space's for every other byte (@see ToriRSChrome_FontDrawsByte). 0 for a
 * game face.
 */
int
ToriRSChrome_FontAdvanceUnits(int font_slot, unsigned char c);

/**
 * Whether byte `c` has a glyph slot in a UI face's atlas: the 94 printable
 * ASCII characters, 0x21..0x7E.
 *
 * A struct ToriDraw_Font holds 94 glyphs and a table from byte to glyph
 * (3rd/toridraw/toridraw_font.h), and a UI face spends them on exactly these
 * -- not on the game faces' set, which has the pound sign for the backtick
 * and draws no vertical bar. The faces have outlines for the rest of Latin-1
 * and the atlas has nowhere to put them, so any other byte measures and
 * draws as a space until the atlas grows. The bake builds its byte-to-glyph
 * table from this function, so the two cannot disagree.
 */
int
ToriRSChrome_FontDrawsByte(unsigned char c);

enum ToriRSChromePrimKind
{
    TORIRS_CHROME_PRIM_RECT = 0,
    TORIRS_CHROME_PRIM_TEXT,
    /**
     * One blit of a baked skin image, into `w` x `h` or at its native size
     * when those are 0.
     *
     * Tiling is still a loop up here rather than a repeat mode down in the
     * renderer -- a parchment is a handful of native-size copies, and the clip
     * rect bounds the count. The destination box exists for the other case:
     * chrome authored at 1x and drawn at 2x or 3x, and the scrollbar grip,
     * whose middle piece is one 16x5 image stretched over the run between its
     * two caps exactly as ~script31 stretches it.
     */
    TORIRS_CHROME_PRIM_SPRITE,
    /** A diagonal of the x/y/w/h box, matching UITreeEntityOverlay LINE. */
    TORIRS_CHROME_PRIM_LINE,
};

/**
 * Which baked image a sprite primitive draws.
 *
 * Semantic slots, not archive ids: the chrome names *what the image is for*
 * and whoever draws the display list maps that onto whatever it uploaded, the
 * same indirection the font slots already use. That is what lets the skin be
 * re-baked from a different cache, or be absent entirely, without this module
 * knowing.
 */
enum ToriRSChromeSkinSlot
{
    /** Tiled behind a window panel's content. */
    TORIRS_CHROME_SKIN_PANEL_BODY = 0,
    /**
     * The six pieces of the reference scrollbar, in the order ~script31 builds
     * them: two 16x16 arrow buttons, a track, and a three-part grip whose
     * middle stretches between two fixed caps.
     *
     * Six sprites and not one nine-slice because that is how the cache ships
     * it -- the bar the game draws beside every CS2 list is exactly these
     * images at exactly these sizes, so a bar assembled from them is the same
     * bar rather than a drawing of one.
     */
    TORIRS_CHROME_SKIN_SCROLL_UP,
    TORIRS_CHROME_SKIN_SCROLL_DOWN,
    TORIRS_CHROME_SKIN_SCROLL_TRACK,
    TORIRS_CHROME_SKIN_SCROLL_GRIP_TOP,
    TORIRS_CHROME_SKIN_SCROLL_GRIP_MID,
    TORIRS_CHROME_SKIN_SCROLL_GRIP_BOTTOM,
    /** Tiled behind an open dropdown list. A *different* tile from the panel
     *  body -- the cache backs the floating list with its own, lighter one. */
    TORIRS_CHROME_SKIN_DROPDOWN_BODY,
    /**
     * The wrench that launches the plugin window from the gameframe's strip.
     *
     * Not chrome the model draws -- nothing here emits it -- but baked
     * alongside the rest because it is the same kind of thing and wants the
     * same guarantee: the launcher must not depend on a cache archive id.
     * Sprite 785 is the OSRS wrench; on any other cache that id is some
     * unrelated image, so resolving it at runtime gives the wrong picture
     * rather than no picture.
     */
    TORIRS_CHROME_SKIN_PLUGIN_ICON,
    /**
     * The on/off pair the interfaces use for every boolean setting: a green
     * tick in a circle, a red cross in a circle, both 17x17.
     *
     * A checkbox is a SPRITE in this game, not a drawn box -- open any
     * settings panel and there is no square with a mark in it anywhere. The
     * flat box-and-blob is still here as the fallback for a build with no
     * skin, but where the skin is present these are what a checkbox is.
     */
    TORIRS_CHROME_SKIN_CHECK_ON,
    TORIRS_CHROME_SKIN_CHECK_OFF,
    /**
     * The interfaces' own panel frame, as an EIGHT-piece nine-slice: four 32x32
     * corners carrying an L of rail along their outer edges, and four 6px edges
     * stretched along their runs.
     *
     * This is the border the gameframe's popout strip (interface 728) draws
     * around the panels that mount in it -- literally the same sprites, read
     * off the live strip rather than guessed at. An earlier bake took the thin
     * black nine-slice sitting beside them in the cache (5814-5822); those
     * components are `hidden=1` on every frame the strip draws, which is
     * exactly the kind of thing a screenshot cannot tell you and a component
     * dump can.
     *
     * The corners are ROUNDED -- their outer pixel is transparent -- so the
     * pieces are blitted at their baked size rather than stretched through one
     * box, and the order below is the order dbg_push_frame draws them in.
     *
     * NO CENTRE. The cache authors one and the strip never shows it: the
     * panel's own tradebacking is already under the frame, and painting a flat
     * brown over the parchment would be the frame erasing the surface it
     * frames. A slot for an image nothing draws is a slot every consumer has to
     * carry, so it is not baked at all.
     *
     * @see TORIRS_CHROME_M_FRAME / _M_FRAME_CORNER for the two thicknesses, and
     * why an edge is baked cropped out of its 32x32 tile.
     */
    TORIRS_CHROME_SKIN_FRAME_TOP_LEFT,
    TORIRS_CHROME_SKIN_FRAME_TOP,
    TORIRS_CHROME_SKIN_FRAME_TOP_RIGHT,
    TORIRS_CHROME_SKIN_FRAME_LEFT,
    TORIRS_CHROME_SKIN_FRAME_RIGHT,
    TORIRS_CHROME_SKIN_FRAME_BOTTOM_LEFT,
    TORIRS_CHROME_SKIN_FRAME_BOTTOM,
    TORIRS_CHROME_SKIN_FRAME_BOTTOM_RIGHT,
    /**
     * The interfaces' own window X, and the same button with its bevel
     * inverted -- which is what this game's buttons do under the cursor.
     *
     * A CLOSE BUTTON IS NOT A DISMISS MARK. The red cross this replaces
     * (`CHECK_OFF`) is the game's *no* answer -- the other half of the tick, as
     * it appears against every boolean setting -- and using it to shut a window
     * read as "reject" rather than "close". Sprites 831/832 are the button the
     * interfaces actually put in a title bar.
     *
     * The pair is one image twice, lit from opposite corners: the glyph pixels
     * are identical and only the bevel flips, so the resting button reads as
     * raised and the hovered one as pressed in. That is the whole hover effect
     * and it is why the accent outline every other control wears is *not* drawn
     * over this one -- the art already says it.
     *
     * 16x16, matching the scrollbar arrows rather than the 24x24 pair beside
     * them in the cache (799/800, the same button drawn larger). The title
     * bar's button box is 14 at 1x chrome scale, and the bake has no scale
     * variants: the larger art would land there as a 0.58x downscale, which is
     * the speckling this chrome already avoids everywhere else.
     */
    TORIRS_CHROME_SKIN_CLOSE,
    TORIRS_CHROME_SKIN_CLOSE_OVER,
    /**
     * Pop out into a window of its own, and put it back -- each with the same
     * hover half the close button has.
     *
     * SYNTHESIZED, and the only art here that is. There is no pop-out button
     * anywhere in the cache: the game has no window that leaves its frame, so
     * there is no archive to name. What the bake does instead is borrow the
     * close button's PLATE -- its frame, bevel, face, ink and hover treatment,
     * all of it the cache's -- and stamp an arrow where the X was
     * (spritebake's `--stamp`). Only the eight by eight pixels in the middle
     * are ours, so a re-bake against another revision carries these along with
     * the real buttons rather than leaving them at last year's palette.
     *
     * A text glyph beside them was the alternative, and what shipped first: an
     * arrow from the system font, at the system font's weight, next to a
     * button drawn in 2005. The two read as furniture from two programs.
     *
     * Only the web presentation puts a window in a tab, so only it draws
     * these. They are in the shared enum anyway because the bake is shared --
     * a slot the page can ask for has to exist on the client that answers.
     */
    TORIRS_CHROME_SKIN_POPOUT,
    TORIRS_CHROME_SKIN_POPOUT_OVER,
    TORIRS_CHROME_SKIN_DOCK,
    TORIRS_CHROME_SKIN_DOCK_OVER,
    /**
     * The OTHER boolean the interfaces draw: a bordered 18x18 well with a
     * green tick in it, and the same well empty.
     *
     * Archives 2847/2848, and the second answer to "what is a checkbox in this
     * game". The tick/cross pair above is the settings page's; this one is the
     * bordered box a quest journal, a make-x list or a slayer task filter puts
     * beside a row, and it is what most people picture when they hear
     * checkbox. Which of the two a chrome wears is a choice rather than a
     * fallback -- @see enum ToriRSChromeCheckStyle -- so BOTH are baked and
     * nothing here decides.
     *
     * 18x18 and not 17x17, which is the whole reason the box size is a
     * function of the style rather than one constant: the art is drawn at its
     * baked size or it speckles. @see TORIRS_CHROME_M_BOX_SQUARE.
     *
     * OFF IS AN EMPTY WELL, not a red cross -- the pair is one control in two
     * states rather than two answers, which is exactly the difference between
     * this style and the other one.
     */
    TORIRS_CHROME_SKIN_CHECK_BOX_ON,
    TORIRS_CHROME_SKIN_CHECK_BOX_OFF,
    /*
     * The interfaces' own wide stone BUTTON, in three pieces: two 36x36 caps
     * with the rounded corners on their outer edges, and a 20x36 tile that
     * repeats to fill whatever is between them. It is the button the logout
     * interface's "Logout" and "World Switcher" rows are drawn with.
     *
     * Baked here rather than named by cache id, because it is drawn by
     * CHROME -- the client's own furniture, which has to look the same on a
     * cache that does not contain it, on a cache that failed to open, and on
     * the frames of 2004 that have no such art at all. That is the same reason
     * every other slot above is baked, and the reason a `[component:]` can now
     * ask for one by `sprite=chrome:<slot>`.
     */
    TORIRS_CHROME_SKIN_BUTTON_LEFT,
    TORIRS_CHROME_SKIN_BUTTON_MID,
    TORIRS_CHROME_SKIN_BUTTON_RIGHT,
    /*
     * The map editor's slots (docs/MAPED_DESIGN.html #chrome, the "Slots the
     * editor needs" table). Every one is a cache sprite found with
     * `spritebake --list` against cache.osrs241 and named in the bake's
     * recipe by archive id; none needed synthesising, so the recipe carries
     * no new --stamp. The archive each came from is in the generated file's
     * header, beside its size.
     *
     * Tool rail icons: the world map's 15x15 function discs where one reads
     * as the tool (crosshair, flag, arrow, curved arrow, crate), the 16x16
     * chevrons for raise/lower (the Levels button), and -- since the rail
     * outgrew the world map's vocabulary -- discs DRAWN on the crosshair's
     * plate by spritebake's `--disc` (Flatten, Smooth, the two paints,
     * Delete here; the eleven at the end of the enum). The design and the
     * shape rules: docs/MAPED_DESIGN.html #chrome.
     */
    TORIRS_CHROME_SKIN_TOOL_SELECT,
    TORIRS_CHROME_SKIN_TOOL_RAISE,
    TORIRS_CHROME_SKIN_TOOL_LOWER,
    TORIRS_CHROME_SKIN_TOOL_FLATTEN,
    TORIRS_CHROME_SKIN_TOOL_SMOOTH,
    TORIRS_CHROME_SKIN_TOOL_PAINT_UNDERLAY,
    TORIRS_CHROME_SKIN_TOOL_PAINT_OVERLAY,
    TORIRS_CHROME_SKIN_TOOL_FLAGS,
    TORIRS_CHROME_SKIN_TOOL_PLACE,
    TORIRS_CHROME_SKIN_TOOL_MOVE,
    TORIRS_CHROME_SKIN_TOOL_ROTATE,
    TORIRS_CHROME_SKIN_TOOL_DELETE,
    /** The bank's search glass, for catalog fields. */
    TORIRS_CHROME_SKIN_SEARCH,
    /** Tree expander, closed (pointing right) and open (pointing down). */
    TORIRS_CHROME_SKIN_TREE_CLOSED,
    TORIRS_CHROME_SKIN_TREE_OPEN,
    /** options_radio_buttons frames 2 (on) and 0 (off), 17x17 like CheckOn. */
    TORIRS_CHROME_SKIN_RADIO_ON,
    TORIRS_CHROME_SKIN_RADIO_OFF,
    /** The settings tab's slider: the plain middle of its track (repeated
     *  across the track; the caps are SLIDER_TRACK_LEFT/RIGHT below) and the
     *  brightness slider's bobble (2858). */
    TORIRS_CHROME_SKIN_SLIDER_TRACK,
    TORIRS_CHROME_SKIN_SLIDER_KNOB,
    /** A 7x11 drag handle, centred on a splitter's grip band. */
    TORIRS_CHROME_SKIN_SPLITTER_GRIP,
    /** Output-console glyphs: a warning mark and an error cross. */
    TORIRS_CHROME_SKIN_WARNING,
    TORIRS_CHROME_SKIN_ERROR,
    /** RUN / stop / build / save, for the main window's command strip. */
    TORIRS_CHROME_SKIN_RUN,
    TORIRS_CHROME_SKIN_STOP,
    TORIRS_CHROME_SKIN_BUILD,
    TORIRS_CHROME_SKIN_SAVE,
    /** The slider track's two pointed end caps, 8x14 each. Appended rather
     *  than placed beside SLIDER_TRACK so no earlier slot changes index. */
    TORIRS_CHROME_SKIN_SLIDER_TRACK_LEFT,
    TORIRS_CHROME_SKIN_SLIDER_TRACK_RIGHT,
    /**
     * The rest of the tool rail, one disc per tool, appended so no earlier
     * slot moves: a dashed marquee, up/down chevrons (Height raises and
     * lowers in one), a standing figure, a road, a jagged and a flat-topped
     * ground profile, three scattered crates, a brush stroke, a rope loop, a
     * broom, and the pipette the Palette panel's eyedropper buttons wear.
     */
    TORIRS_CHROME_SKIN_TOOL_RECT,
    TORIRS_CHROME_SKIN_TOOL_HEIGHT,
    TORIRS_CHROME_SKIN_TOOL_PLACE_PLAYER,
    TORIRS_CHROME_SKIN_TOOL_PAINT_PATH,
    TORIRS_CHROME_SKIN_TOOL_ROUGHEN,
    TORIRS_CHROME_SKIN_TOOL_SCATTER,
    TORIRS_CHROME_SKIN_TOOL_PLATEAU,
    TORIRS_CHROME_SKIN_TOOL_REGION,
    TORIRS_CHROME_SKIN_TOOL_LASSO,
    TORIRS_CHROME_SKIN_TOOL_TIDY,
    TORIRS_CHROME_SKIN_TOOL_EYEDROPPER,
    TORIRS_CHROME_SKIN_SLOT_COUNT
};

/**
 * Which of the interfaces' two booleans a checkbox wears.
 *
 * Both are the cache's own art, so this is a preference and not a quality
 * ladder: TICK is the settings page's green tick / red cross, BOX is the
 * bordered well with a tick in it that the journals and filter lists use.
 * Default TICK, because that is what every panel in this chrome was built
 * against and a default that silently redraws every existing panel is not a
 * default.
 *
 * It rides on the MODEL rather than on the theme, beside `scale`: a theme is
 * a palette that a host swaps wholesale (TORIRS_CHROME_THEME=flat), and a
 * user's choice of checkbox has no business being reset by one.
 */
enum ToriRSChromeCheckStyle
{
    /** 8380/8379: a green tick, and a red cross for off. */
    TORIRS_CHROME_CHECK_STYLE_TICK = 0,
    /** 2848/2847: a tick in a bordered well, and the empty well for off. */
    TORIRS_CHROME_CHECK_STYLE_BOX = 1,
};

/**
 * The skin slot one style's on/off state is drawn from.
 *
 * Inline and shared rather than a ternary at each draw, because there are five
 * presentations of this chrome and the pairing is the one thing all of them
 * have to agree on: a checkbox showing the tick while its neighbour in another
 * window shows the well is the failure the executor seam exists to prevent.
 *
 * An unknown style draws the TICK pair. That is not a contract violation being
 * swallowed: the value crosses a command stream from a client that may be
 * newer than the executor reading it, and an executor that met a style it does
 * not know is entitled to draw the one it does.
 */
static inline int
ToriRSChrome_CheckSlot(int style, int on)
{
    if( style == TORIRS_CHROME_CHECK_STYLE_BOX )
        return on ? TORIRS_CHROME_SKIN_CHECK_BOX_ON : TORIRS_CHROME_SKIN_CHECK_BOX_OFF;
    return on ? TORIRS_CHROME_SKIN_CHECK_ON : TORIRS_CHROME_SKIN_CHECK_OFF;
}

struct ToriRSChromeRect
{
    int x;
    int y;
    int w;
    int h;
};

/**
 * One entry of the display list. Deliberately flat and POD: the emit layer
 * passes the array through by pointer and the render layer walks it one step
 * at a time, so nothing here may own memory. `text` points into the widget
 * that produced it, which lives as long as the ToriRSChrome does.
 */
struct ToriRSChromePrim
{
    /** enum ToriRSChromePrimKind. */
    int kind;
    int x;
    int y;
    int w;
    int h;
    /** 0xRRGGBB. */
    uint32_t color;
    /** RECT: 1 = filled, 0 = a 1px outline of the same box. */
    int filled;
    /** RECT: corner radius, 0 square. A drawer without round corners may
     *  draw it square. */
    int radius;
    /** LINE: diagonal direction and thickness. */
    uint8_t line_direction;
    uint8_t line_width;
    /** enum ToriRSChromeFontSlot. TEXT only. */
    int font_slot;
    /** TEXT: `y` is the baseline (reference PixFont.drawString), not a box top. */
    int baseline;
    /** TEXT: draw a 1px black drop shadow, as the minimenu rows do. */
    int shadowed;
    /** TEXT: NUL-terminated, owned by the widget that produced this prim. */
    char const* text;
    /** enum ToriRSChromeSkinSlot. SPRITE only. */
    int sprite_slot;
    /** SPRITE: a scene sprite id to draw INSTEAD of the skin slot -- the
     *  model-view widget's rendered preview. 0 = use the skin mapping. */
    int sprite_scene_id;
    /**
     * RECT/SPRITE: the client's transparency, 0 opaque .. 255 invisible.
     *
     * The reference's sense, not an alpha, because the values here are lifted
     * from the scripts that draw the real widget -- the dropdown's row bands
     * are `cc_settrans(220)` and `cc_settrans(200)` -- and a field that reads
     * the other way round would have every one of them written backwards.
     */
    int trans;
    /** Scissor box. Panel content is clipped to the panel's inner rect. */
    struct ToriRSChromeRect clip;
};

/** Chrome colours. All 0xRRGGBB; see torirs_chrome_theme_default. */
struct ToriRSChromeTheme
{
    uint32_t panel_body;
    uint32_t panel_border;
    uint32_t panel_title_bg;
    uint32_t panel_title_text;
    uint32_t text;
    uint32_t text_dim;
    uint32_t accent;
    uint32_t input_bg;
    uint32_t input_border;
    uint32_t input_border_focus;
    uint32_t input_text;
    /**
     * Body fill of a MULTILINE field (TORIRS_CHROME_W_TEXTAREA).
     *
     * A key of its own rather than `input_bg`, because the reference gives the
     * two different colours and the reason is visual rather than arbitrary: a
     * one-line field is mostly full and reads fine at black, and a four-line
     * box mostly is not -- at `input_bg` it reads as a hole cut in the panel.
     * `~script7210` fills it 0x372e22, a shade off the body brown.
     */
    uint32_t textarea_bg;
    uint32_t check_box;
    uint32_t check_mark;
    uint32_t menu_body;
    uint32_t menu_chrome;
    uint32_t menu_text;
    uint32_t menu_hover_text;
    uint32_t separator;

    /* ---- dropdowns, as the cache's own CS2 dropdown draws them -----------
     *
     * Every value below is read off script_3850 (the closed button) and
     * script_9114 (the open list), the two scripts that build every dropdown
     * on the settings page. They are theme keys rather than constants so the
     * flat developer look can stay flat, but the osrs theme is a transcript:
     * a tiled body under a black outline and a grey inset, an arrow sprite on
     * the LEFT, orange shadowed text, and rows that are black veils at
     * alternating transparency with a lighter veil under the cursor.
     */

    /** Outer 1px frame of the closed button (`cc_setcolour(0x0e0e0c)`). */
    uint32_t dropdown_border;
    /** The 1px inset inside it (`cc_setcolour(0x474745)`), which is what makes
     *  the button read as sunk rather than as a plain outlined box. */
    uint32_t dropdown_border_inner;
    /** Button and row text (`0xff981f`). */
    uint32_t dropdown_text;
    /** The colour every veil is drawn in: the row bands, and the one the
     *  closed button wears while hovered. Black in the reference. */
    uint32_t dropdown_veil;
    /**
     * Transparency of the two alternating row bands, and of a hovered row.
     *
     * 220 / 200 / 240 in the reference -- note the hover value is the LARGEST,
     * so the row under the cursor is the one wearing the *thinnest* veil. The
     * highlight is the background showing through, not a colour laid on top.
     */
    int dropdown_band_trans;
    int dropdown_band_trans_alt;
    int dropdown_row_trans_hover;
    /** Veil over the closed button while the cursor is on it (220). */
    int dropdown_hover_trans;

    /* ---- scrollbars -----------------------------------------------------
     *
     * The four colours the client fills an IF1 scrollbar with -- the same
     * values as UITREE_SCROLLBAR_TRACK/GRIP/GRIP_HI/GRIP_LO_ARGB, which this
     * module cannot include (it has no dependencies; see the header note).
     * They are the bar's *flat* form: with the baked skin present the bar is
     * assembled from the CS2 sprites instead and these are not read at all.
     * Both themes carry the client's values, because a scrollbar is chrome
     * rather than palette -- the flat look is a different panel, not a
     * different scrollbar.
     */
    uint32_t scroll_track;
    uint32_t scroll_grip;
    uint32_t scroll_grip_hi;
    uint32_t scroll_grip_lo;

    /**
     * Draw every string with the 1px black drop shadow, not just the menu rows
     * that ask for it per-call.
     *
     * A theme-level flag rather than an edit to each dbg_push_text call site,
     * because "does this skin shadow its text" is a property of the skin: the
     * reference interface shadows all of it, the flat debug look shadows none
     * of it, and a call site that hard-codes 1 could not express either. The
     * per-call argument still wins where it is already 1 (the minimenu rows),
     * so turning this on never *removes* a shadow.
     */
    int text_shadowed;

    /**
     * enum ToriRSChromeFontSlot: the face window-panel rows lay out and draw in.
     *
     * Layout follows it, not just colour -- row height and every measured
     * width come from this slot -- so a skin that picks the game's p12 body
     * face gets game-sized rows rather than debug-sized rows with game-sized
     * glyphs spilling out of them. Panel titles are not affected; those are
     * `font_title`, which in the two older themes is the bold menu face the
     * reference titles with.
     */
    int font_row;

    /**
     * Window-panel row height in chrome pixels at 1x; 0 is the theme's own
     * `row_h_base`, and where that is 0 too the grid's
     * TORIRS_CHROME_M_ROW_H (18).
     *
     * Beside `font_row` because the two move together: the editor's View >
     * Text size Large makes the Menu face the body face, and its line box
     * would crowd an 18 px row -- the design gives Large rows of 22
     * (workbench step 6.0b). Every theme leaves it 0, so no existing panel
     * moves a pixel.
     */
    int row_h;

    /**
     * Draw window-panel bodies as the tiled skin image instead of a flat fill.
     *
     * Off is not a degraded mode, it is the flat look -- and it is also the
     * automatic fallback: whoever draws the list reports which skin slots it
     * actually has, and a panel whose body image never uploaded falls back to
     * `panel_body` on its own. A build with the baked skin module stubbed out
     * therefore still renders, which is the property that lets the skin be
     * optional rather than load-bearing.
     */
    int skin_panel_body;

    /**
     * Draw dropdowns and their scrollbars from the baked skin rather than as
     * flat boxes.
     *
     * Separate from skin_panel_body because the two fail independently: a bake
     * carrying the panel parchment and no scrollbar pieces must still draw a
     * usable bar. As with skin_panel_body, off is the flat look and also the
     * automatic fallback -- each draw checks the slot it is about to use.
     */
    int skin_dropdown;

    /* ---- the faces of the other roles (2026-11-09) ------------------------
     *
     * `font_row` chose the row face and nothing else: titles were the Menu
     * face, keycaps and tooltips the Small face, source text the Menu face,
     * each written at its draw site. A theme that draws in its own faces
     * (torirs_chrome_theme_editor) has to say all of them, so each role is a
     * key. The two older themes name exactly the face that was written, so
     * every number they measure and every glyph they draw is unchanged.
     *
     * A theme is always a copy of a built-in one (ToriRSChrome_Init installs
     * one; a host edits a copy and hands it to ToriRSChrome_SetTheme), which
     * is why these have no "0 means the default" form.
     */
    /** Panel titles, and the title of a MENU panel. Its line box is the title
     *  bar's height. */
    int font_title;
    /** The menu bar's titles and items, a MENU panel's rows, and every other
     *  run of a MENUBAR strip (the editor's status bar is one). */
    int font_menu;
    /** Keycaps, an icon button's badge, tooltips, a menu bar's captions. */
    int font_small;
    /** A CODE view's lines and gutter. */
    int font_code;
    /**
     * TORIRS_CHROME_FONT_ICON when the theme draws its furniture from the icon
     * face: Close, Pop out and Dock, the arrows of a dropdown and a scrollbar,
     * a tree's expander, a checkbox's tick, and the glyph an ICONBUTTON was
     * given (ToriRSChrome_IconButtonSetGlyph). Any other value -- 0 in the
     * two older themes -- is "no icon face": the baked skin art where the
     * theme wears it, else the drawn glyphs (dbg_push_flat_furniture).
     */
    int font_icon;

    /**
     * The theme's own window-panel row height at 1x, used while `row_h` is 0;
     * 0 is the grid's TORIRS_CHROME_M_ROW_H (18).
     *
     * Beside `row_h` rather than in it: `row_h` is the HOST's override (the
     * editor's Text size Large sets it and puts 0 back), and a theme that
     * stated its height there would lose it the first time the host put its
     * own 0 back.
     */
    int row_h_base;

    /**
     * Shadow the strings that ask for one themselves: a MENU panel's rows,
     * the menu bar's runs, a tooltip. 1 in the two older themes (they always
     * were); a flat theme says 0 and gets none anywhere.
     */
    int menu_text_shadowed;

    /**
     * Draw controls flat (1) rather than as the game's settings furniture (0).
     *
     * 0 is every pixel the two older themes drew: a button is the tiled field
     * box with an accent outline under the pointer, a tab is a box, a
     * selected tree row is a veil, a window has the minimenu's inset rails.
     * 1 is the editor's look: a button is a filled plate that lightens under
     * the pointer and fills `button_bg_checked` when pressed, tabs are bare
     * captions with a `tab_marker` line under the selected one, a hovered or
     * selected row is a filled band, a window has one hairline at its edge,
     * captions are left-aligned in their fields, and the pointer never
     * recolours a control's outline. A switch and not a colour, because
     * these are different shapes: no palette turns one into the other.
     */
    int flat_controls;

    /** `flat_controls` only: the corner radius of a button, a field and a
     *  selected row at 1x; 0 is square. */
    int corner;
    /** `flat_controls` only: a boolean is a sliding switch, not a box. */
    int switches;
    /** A labelled dropdown has a line of its own, its label above it, whatever
     *  the label's length: beside the label a narrow pane leaves the field, and
     *  the list that opens from it, a third too little for its options' names.
     *  0: only a label too long for the label column goes above its field. */
    int dropdown_label_above;

    /* ---- colours the draw code used to borrow (2026-11-09) ----------------
     *
     * Each of these was `accent`, `menu_hover_text` or another key standing
     * in for a role it did not name. The two older themes set each to the
     * key (or the literal) the draw site read, so nothing they draw moves.
     */
    /** A pressable caption under the pointer (was `accent`). */
    uint32_t text_hover;
    /** A control's outline under the pointer, a slider knob's ring, an open
     *  colour picker's swatch (was `accent`). Not read for a button's plate
     *  when `flat_controls` is set. */
    uint32_t outline_hover;
    /** `flat_controls` only: a button's plate at rest, under the pointer,
     *  pressed or checked, and its hairline. */
    uint32_t button_bg;
    uint32_t button_bg_hover;
    uint32_t button_bg_checked;
    uint32_t button_border;
    /** The selected row of a list: the band (its transparency in the
     *  client's sense, 0 opaque) and, under `flat_controls`, the row's ink.
     *  Was `accent` at 160 with the ink left alone. */
    uint32_t selection_bg;
    int selection_trans;
    uint32_t selection_text;
    /** The band under a hovered list row (was `dropdown_veil` at
     *  `dropdown_row_trans_hover`); under `flat_controls` also under a hovered
     *  tree row, tab, tool button and menu-bar item. */
    uint32_t row_hover;
    int row_hover_trans;
    /** The band behind a text field's content when it is all selected (was
     *  `input_border_focus` at 150). */
    uint32_t text_selection;
    int text_selection_trans;
    /** A keycap: its plate, its hairline and its chord (were `input_bg`,
     *  `dropdown_border_inner` and `menu_hover_text`). */
    uint32_t keycap_bg;
    uint32_t keycap_border;
    uint32_t keycap_text;
    /** A tooltip: its body, its edge and its text (were `menu_body`,
     *  `menu_chrome` and `menu_hover_text`). */
    uint32_t tooltip_bg;
    uint32_t tooltip_border;
    uint32_t tooltip_text;
    /** A MENU panel's title, on its `menu_chrome` bar (was `menu_body`). */
    uint32_t menu_title_text;
    /** `flat_controls` only: the line under the selected tab. */
    uint32_t tab_marker;
    /** A slider's knob with no skin, at rest and under the pointer or the
     *  drag (were `scroll_grip` and `accent`). */
    uint32_t slider_knob;
    uint32_t slider_knob_hover;
    /** The filled part of a progress row (was `check_mark`). */
    uint32_t progress_fill;
    /** The resize grip's dots (was `panel_border`). */
    uint32_t grip;
    /** An error row's outline and text when the row states no colour (was
     *  the literal 0xFF5555). */
    uint32_t error;
};

/** The flat developer look: grey chrome, no shadows, no sprites. */
extern struct ToriRSChromeTheme const torirs_chrome_theme_default;

/**
 * The map editor's own look (2026-11-09): a dark tool palette on the model of
 * VS Code's "Dark+", drawn in the vendored UI faces.
 *
 * No skin and no text shadow; `flat_controls`; rows in TORIRS_CHROME_FONT_UI
 * at 22 px, titles in _UI_BOLD, keycaps and tooltips in _UI_SMALL, source in
 * _UI_MONO, furniture from _ICON; one accent (0x3794FF: the focus ring, a
 * ticked box, the selected tab's line) and one selection fill (0x094771,
 * under white). Nothing in it is yellow. Body text on the body is 9.5:1 and
 * dim text 5.6:1 (tools/chrome_ui_theme_preview.py prints the table).
 *
 * It names font slots the drawer has to be able to draw: a host installs it
 * only where every text prim's slot reaches a face
 * (UITreeSceneBridge_EnsureDebugFonts registers all of them).
 */
extern struct ToriRSChromeTheme const torirs_chrome_theme_editor;

/**
 * The plugin window's look on a platform that paints the chrome itself
 * (docs/CHROME_PROTOCOL.md; the canvas "ToriRS chrome redesign"): flat
 * graphite, one pale accent, round controls, switches. The colours a row
 * states are the game's data; the chrome itself has the one accent.
 */
extern struct ToriRSChromeTheme const torirs_chrome_theme_graphite;

/**
 * The reference interface palette.
 *
 * Every value here is a colour the game itself uses -- the minimenu's body
 * brown, its black chrome strips, its yellow hover and the brown-on-black it
 * titles with -- so a panel drawn in this theme and a real game widget on
 * screen together read as one system rather than two. Paired
 * with a baked skin (struct ToriRSChromeSkin) it gets the sprite art as well; on its
 * own it is already the right colours in the right places, which is most of
 * what makes chrome look like it belongs.
 */
extern struct ToriRSChromeTheme const torirs_chrome_theme_osrs;

enum ToriRSChromePanelStyle
{
    /** Bordered background with a title bar. */
    TORIRS_CHROME_PANEL_WINDOW = 0,
    /**
     * A horizontal strip of menu titles across the top of the screen -- the
     * File/Edit bar. Its widgets lay out left to right in one row instead of
     * stacking, and the intended child is a menu-mode dropdown
     * (ToriRSChrome_MenuDrop): the title is the whole closed state, and the
     * option list opens beneath it as the menu.
     */
    TORIRS_CHROME_PANEL_MENUBAR = 2,
    /**
     * The minimenu's chrome: body fill, black title bar, black separator and
     * side/bottom border strips, shadowed rows that go accent-coloured on
     * hover. Geometry comes from UIMinimenu_LayoutFromLineBox so the two
     * cannot drift apart. Rows read top-to-bottom (the reference minimenu
     * draws bottom-to-top because its option list is built in reverse; a
     * debug menu is authored in the order it is read).
     */
    TORIRS_CHROME_PANEL_MENU = 1,
    /**
     * A strip of TORIRS_CHROME_W_ICONBUTTONs: no title bar, no rails, the
     * buttons laid left to right and wrapped at the panel's fixed width. A
     * fixed width of one button is the vertical tool rail; no fixed width is
     * one row, the viewer window's thin toolbar. Widgets of any other kind in
     * a toolbar are skipped -- a strip holds buttons.
     */
    TORIRS_CHROME_PANEL_TOOLBAR = 3,
};

/**
 * Which edge of the surface a WINDOW panel is docked to (the main window's
 * layout). Docked panels are placed by Build from ToriRSChrome_SetSurface's
 * box in panel order -- each takes its `dock_size` off the edge it names from
 * what the panels before it left -- and FILL takes the rest. A docked panel's
 * inner edge is a splitter: dragging it resizes the panel, and the panels
 * after it reflow. NONE is a floating panel, placed by its owner as before.
 */
enum ToriRSChromeDock
{
    TORIRS_CHROME_DOCK_NONE = 0,
    TORIRS_CHROME_DOCK_LEFT,
    TORIRS_CHROME_DOCK_RIGHT,
    TORIRS_CHROME_DOCK_TOP,
    TORIRS_CHROME_DOCK_BOTTOM,
    TORIRS_CHROME_DOCK_FILL,
};

/** PANEL_MODE flag: the panel is modal. @see ToriRSChrome_PanelSetModal. */
#define TORIRS_CHROME_PANEL_MODE_MODAL 0x1

/**
 * The LAYERS panels are stacked in (ToriRSChrome_PanelSetLayer), lowest first.
 * One order serves the drawing and every hit test: ascending layer, then --
 * inside a layer -- a maximised panel over the rest, then the raise serial,
 * then the panel's index. Modal panels, the open dropdown list, the colour
 * popup and the tooltip stay above every layer, as they always were.
 *
 * BASE is every panel's layer until something says otherwise, and a BASE
 * panel never raises: with nothing above BASE the order is the panel array's,
 * which is the order this chrome drew and hit in before layers existed
 * (2026-11-09) -- the game client's panels do not move.
 */
#define TORIRS_CHROME_LAYER_BASE 0
/** A floating window: over every docked one, raised when shown or pressed. */
#define TORIRS_CHROME_LAYER_FLOAT 1
/** Always on top: a menu bar, a status bar, a tool rail -- and a popup panel
 *  (a context menu) that must open over the floating windows. Raised when
 *  shown, so a popup comes up over the bars; never by a press. */
#define TORIRS_CHROME_LAYER_TOP 2

enum ToriRSChromeWidgetKind
{
    TORIRS_CHROME_W_LABEL = 0,
    TORIRS_CHROME_W_CHECKBOX,
    TORIRS_CHROME_W_TEXTINPUT,
    TORIRS_CHROME_W_SEPARATOR,
    TORIRS_CHROME_W_MENUITEM,
    /**
     * A closed row showing the current choice; clicking it opens the shared
     * popup list. See `dropdown_open` on struct ToriRSChrome for why the list is
     * shared rather than per-widget.
     */
    TORIRS_CHROME_W_DROPDOWN,
    /**
     * A rendered model preview: draws one scene sprite the HOST rendered and
     * registered (a model rasterised through the same pipeline as inventory
     * icons). The chrome stays a non-rasteriser -- it draws a handle, and
     * which pixels that handle holds is the host's business.
     */
    TORIRS_CHROME_W_MODELVIEW,
    /**
     * A pressable box with a centred caption. Activates on release inside it,
     * like every other clickable row.
     *
     * Distinct from MENUITEM, which is a line of text that happens to be
     * clickable: a button LOOKS pressable when nothing else on the row says so.
     * A settings panel needs that -- "Save" as a bare text row beside a column
     * of labels reads as another label, and the one control that commits the
     * user's edits is the last one that should have to be discovered.
     */
    TORIRS_CHROME_W_BUTTON,
    /**
     * A strip of tab titles across one row; the selected one names which of the
     * panel's other widgets lay out at all (see ToriRSChromeWidget::tab).
     *
     * ONE widget holding N titles rather than one widget per tab, because the
     * layout engine stacks rows vertically: N sibling widgets would be N rows,
     * and a horizontal strip would need a second layout mode to exist. Titles
     * are BORROWED exactly as a dropdown's options are, and for the same
     * reason -- the caller already holds them.
     */
    TORIRS_CHROME_W_TABSTRIP,
    /**
     * A roster row: a name, an optional settings affordance, and a switch --
     * the shape RuneLite's plugin list uses, and the reason this is a kind of
     * its own rather than a checkbox with extras.
     *
     * A CHECKBOX is one control: box, label, one hit zone. This is a row of
     * THREE zones with two different outcomes -- flip the switch, or open this
     * entry's own page -- and a list of them is a NAVIGATION surface rather
     * than a form. Tabs were the alternative and they do not scale: one tab
     * per plugin fits four titles across a panel and then starts compressing
     * captions to initials, where a list scrolls to any length.
     *
     * The action zone reports through `ToriRSChrome_ActivationWasAction`
     * beside the ordinary activation latch, so a host drains both from the one
     * loop it already has.
     */
    TORIRS_CHROME_W_LISTROW,
    /**
     * An HSL16 colour field: a swatch, an editable "#RRGGBB", and a popup of
     * three bars -- hue, saturation, lightness -- that are the game's own
     * colour axes rather than a rendering of RGB.
     *
     * A MODEL FACE IS NOT RGB. It is a 6-bit hue / 3-bit saturation / 7-bit
     * lightness index into the revision's palette (ToriRSChrome_Hsl16ToRgb),
     * and every colour a plugin hands the engine is quantised onto one of
     * those 32768 entries whether it asked to be or not. A picker that offered
     * 24-bit RGB would therefore be lying about its own precision: two hexes
     * the user can tell apart in the field land on one palette entry on
     * screen. Picking ON the axes makes every reachable value a value the
     * renderer can actually produce, and makes the quantisation visible where
     * it happens instead of at the far end of the pipeline.
     *
     * The value lives in `selected` (packed HSL16) and `text` mirrors it as
     * "#RRGGBB" -- editable, because a hex out of a wiki or another client is
     * how a colour usually arrives, and because the config store this feeds is
     * textual. `checked` says whether the popup is open, which lets a web
     * executor keep its own DOM bars in step without a separate property.
     */
    TORIRS_CHROME_W_COLORPICK,
    /**
     * A multiline text field: a header line, then a box `rows` lines tall that
     * the value word-wraps down.
     *
     * NOT a TEXTINPUT that happens to be taller. The two differ in what they
     * are FOR, and every difference below follows from it:
     *
     *   - The caption sits ABOVE the box, full width, instead of in the
     *     104px label column. That column is what makes a page of one-line
     *     settings line up; against a four-line list it is a third of the
     *     width taken from the one control that needs it.
     *   - Enter INSERTS a newline instead of committing, and Home/End address
     *     the LINE rather than the value -- which is what makes it editable at
     *     all once there is more than one line to be on.
     *   - The value wraps. A single-line field scrolls its content sideways
     *     under a fixed caret; this one reflows, so where the caret is depends
     *     on the box's width and has to be recomputed from it.
     *
     * The shape is the cache's own. `~script7213` (interface 650, the
     * ground-items settings page) builds the highlight and filter lists as a
     * 0x372e22 rect under a type-12 input with the settings frame around it;
     * see the note in torirs_chrome_metrics.h for the transcript. Both of
     * those hold a comma-separated list of item names, which is exactly the
     * kind of value a one-line field cannot show enough of to edit.
     */
    TORIRS_CHROME_W_TEXTAREA,
    /**
     * A bounded plugin-drawn region: an optional caption row followed by a
     * framed well of `view_h` pixels. ToriRSChrome draws only the well; the
     * application composites the selected plugin's retained primitives into
     * its inner rectangle, clipped to `custom_clip_*`.
     *
     * It is a kind of its own rather than a MODELVIEW because its pixels and
     * input belong to a plugin generation/widget serial, not to a scene
     * sprite, and because it expands to the content column's whole width.
     */
    TORIRS_CHROME_W_CUSTOM,
    /**
     * One row of a tree: a LISTROW with a DEPTH (indent), an EXPANDER
     * (none, closed, open) and a selected state. The children of a closed row
     * are simply not widgets -- the host adds the rows it wants shown, so a
     * component tree of thousands of nodes costs only its expanded part.
     *
     * `iaux` is the depth (shape: rides WIDGET_ADD's `w`), `ivalue` the
     * expander (enum ToriRSChromeTreeExpander), `checked` the selection. A
     * click on the expander flips it and activates with
     * ToriRSChrome_ActivationWasExpand; a click anywhere else selects the row
     * (and deselects the panel's other tree rows) and activates.
     */
    TORIRS_CHROME_W_TREE,
    /**
     * A scrollable list that owns its row COUNT and nothing else. It shows
     * `rows` rows from `imin` (the first visible row) and asks the host for
     * their text: ToriRSChrome_VListWindow says which rows are on screen and
     * ToriRSChrome_VListSetRow fills one. A catalog of fifty thousand records
     * is one widget and `rows` copied strings -- the chrome never holds the
     * list. `ivalue` is the selected row (-1 none), `imax` the row count.
     */
    TORIRS_CHROME_W_VLIST,
    /**
     * A sprite-faced button: `ivalue` names the skin slot drawn on it,
     * `checked` is its PRESSED state (the active tool), `label` its accessible
     * name and the tooltip it shows when it has no tooltip of its own. A run of
     * them packs left to right; a TORIRS_CHROME_PANEL_TOOLBAR is a strip of
     * nothing else. Activates on release like a BUTTON; whether that presses it
     * is the host's call (a tool rail is exclusive, a toggle is not).
     *
     * Under a theme with an icon face it draws its GLYPH instead of the skin
     * slot, where it was given one (ToriRSChrome_IconButtonSetGlyph).
     */
    TORIRS_CHROME_W_ICONBUTTON,
    /**
     * A track and a knob over an integer range: `ivalue` in [`imin`, `imax`]
     * in steps of `istep`. Dragging the knob sweeps the value and activates
     * on release; the wheel and Left/Right step it. The label sits in the
     * label column like any one-line field, the value is printed after the
     * track.
     */
    TORIRS_CHROME_W_SLIDER,
    /**
     * A CHECKBOX that is one of a group: `iaux` is the group id (shape),
     * `checked` whether it is the chosen one. Choosing one clears every other
     * radio of the same panel and group. Drawn with the settings page's own
     * radio art.
     */
    TORIRS_CHROME_W_RADIO,
    /**
     * Source text: a VLIST of LINES with a gutter of line numbers, the menu
     * face, a caret, and a highlight span list the host supplies per visible
     * line (ToriRSChrome_CodeAddSpan). Like VLIST it owns only the line count
     * and the window: the host holds the document and fills the visible lines.
     * Edits are not applied to anything but the visible line they touch; each
     * one is queued as a TORIRS_CHROME_EVENT_CODE_* for the host to apply to
     * its document, which then restates the lines. `ivalue` is the caret line,
     * `caret` its column, `imin` the first visible line, `imax` the count.
     */
    TORIRS_CHROME_W_CODE,
    /**
     * A CUSTOM well whose content the CHROME draws: the host lists rects,
     * lines and captions in well-local logical pixels (ToriRSChrome_GraphRect
     * and friends), each rect optionally carrying a HIT KEY. A press, drag,
     * release, secondary click, hover or wheel over the well is queued as a
     * TORIRS_CHROME_EVENT_GRAPH_* carrying the key of the topmost keyed rect
     * under the pointer (0 for none) and the local point. The dialogue graph
     * and the square picker are this.
     */
    TORIRS_CHROME_W_GRAPH,
    /**
     * A removed widget's slot, waiting on the free list.
     *
     * A kind rather than a flag so a stale handle is inert everywhere at once:
     * layout, drawing and hit testing all switch on kind already, and
     * dbg_valid_widget rejects it, so a caller that kept a handle across a
     * ToriRSChrome_PanelClearWidgets addresses nothing instead of addressing
     * whatever was recycled into the slot.
     */
    TORIRS_CHROME_W_FREE,
};

/**
 * Semantic shape of a TORIRS_CHROME_W_LABEL.
 *
 * The first browser implementation collapsed all read-only panel nodes to a
 * generic text span and tried to recover their meaning from colour. Keeping
 * the public panel kind through this internal seam lets the DOM executor use
 * real headings, paragraphs, definition rows, progress meters and alerts.
 * Values ride WIDGET_ADD's kind-specific `w` shape field and are immutable for
 * the life of the widget.
 */
enum ToriRSChromeLabelStyle
{
    TORIRS_CHROME_LABEL_PLAIN = 0,
    TORIRS_CHROME_LABEL_HEADING,
    TORIRS_CHROME_LABEL_PARAGRAPH,
    TORIRS_CHROME_LABEL_KEY_VALUE,
    TORIRS_CHROME_LABEL_PROGRESS,
    TORIRS_CHROME_LABEL_ERROR,
    TORIRS_CHROME_LABEL_STYLE_COUNT,
};

/** TREE row expander states (ToriRSChromeWidget::ivalue). */
enum ToriRSChromeTreeExpander
{
    TORIRS_CHROME_TREE_LEAF = 0,
    TORIRS_CHROME_TREE_CLOSED = 1,
    TORIRS_CHROME_TREE_OPEN = 2,
};

/** What a ToriRSChromeEvent reports. */
enum ToriRSChromeEventKind
{
    TORIRS_CHROME_EVENT_NONE = 0,
    /** Primary button went down over the well: `key`, `x`, `y`. */
    TORIRS_CHROME_EVENT_GRAPH_PRESS,
    /** The pointer moved with the button held; consecutive drags coalesce. */
    TORIRS_CHROME_EVENT_GRAPH_DRAG,
    /** ...and came back up, wherever it is now. */
    TORIRS_CHROME_EVENT_GRAPH_RELEASE,
    /** Secondary click: `key`, `x`, `y`. */
    TORIRS_CHROME_EVENT_GRAPH_MENU,
    /** The hovered key changed (`key` 0 when off every keyed rect). */
    TORIRS_CHROME_EVENT_GRAPH_HOVER,
    /** Wheel over the well: `value` is the delta in notches, POSITIVE UP
     *  (away from the user), as the platform and the integer wheel give it
     *  (LibToriRS_Input mouse_wheel_y). A well that zooms comes closer on a
     *  positive notch, as the World camera does (the editor's pointer
     *  convention, editor/editor_pointer.h). */
    TORIRS_CHROME_EVENT_GRAPH_WHEEL,
    /** Line `line` is now `text`. */
    TORIRS_CHROME_EVENT_CODE_REPLACE,
    /** Line `line` splits at column `col` (Enter). */
    TORIRS_CHROME_EVENT_CODE_SPLIT,
    /** Line `line` joins the line after it (Delete at its end, or Backspace at
     *  column 0 of line `line + 1`). */
    TORIRS_CHROME_EVENT_CODE_JOIN,
    /** A key while the well has focus (it takes it on a press): `value` is
     *  the printable character ('+', '-', '=', '_') or, negated, the enum
     *  ToriRSChromeKey (the arrows, Enter, Backspace, Escape -- Escape then
     *  releases the focus). `col` holds EDITOR_HK_MOD_-style modifier bits
     *  (1 Ctrl, 2 Shift, 4 Alt) when the presentation knows them (the DOM's
     *  keydown does), 0 when it does not (the host's own shift state says). */
    TORIRS_CHROME_EVENT_GRAPH_KEY,
    /** A pinch over the well (a trackpad's magnify, a touch spread, a
     *  browser's ctrl+wheel, or ctrl+wheel itself): the content under `x`,
     *  `y` (the centre) is to scale by `value` / 65536 (> 1 apart, zoom in).
     *  @see ToriRSChrome_Pinch. */
    TORIRS_CHROME_EVENT_GRAPH_PINCH,
    /** A trackpad scroll over the well, exact: `dx`, `dy` in 1/256 well
     *  logical px, the platform's own direction setting applied (+dy scroll
     *  up = content down, +dx scroll right = content left); `x`, `y` the
     *  pointer. A mouse wheel never sends this; it stays GRAPH_WHEEL.
     *  @see ToriRSChrome_Scroll. */
    TORIRS_CHROME_EVENT_GRAPH_SCROLL,
    /** A pan over a MODELVIEW: orbit the model by `dx` (yaw) and `dy`
     *  (pitch), 1/256 well logical px, the way the fingers moved. A twist
     *  over it orbits too, by `value`: the turn's yaw, radians x 65536
     *  (+ clockwise, the fingers' way; dx and dy 0). @see ToriRSChrome_Gesture. */
    TORIRS_CHROME_EVENT_VIEW_ORBIT,
    /** A pinch over a MODELVIEW: `value` / 65536 is the ratio since the last
     *  (> 1 apart, closer). @see ToriRSChrome_Gesture. The wheel over it
     *  zooms by the same event (ToriRSChrome_WheelFrame). */
    TORIRS_CHROME_EVENT_VIEW_ZOOM,
    /** A double middle-click on a MODELVIEW: frame the model again, as its
     *  panel's Reset view does. @see ToriRSChrome_ViewReset. */
    TORIRS_CHROME_EVENT_VIEW_RESET,
};

/** One queued GRAPH gesture or CODE edit. @see ToriRSChrome_TakeEvent. */
struct ToriRSChromeEvent
{
    int kind;
    int widget;
    /** The widget's serial when queued; a recycled handle cannot claim it. */
    int serial;
    int key;
    int x;
    int y;
    int value;
    /** GRAPH_SCROLL: the deltas, 1/256 well logical px. */
    int dx;
    int dy;
    int line;
    int col;
    char text[TORIRS_CHROME_INPUT_MAX];
};

/** One retained visible-row slot of a VLIST or CODE widget. */
struct ToriRSChromeVRow
{
    /** Owning widget handle, -1 for a free slot. */
    int owner;
    /** Absolute row this slot holds text for, -1 when the host has not filled
     *  it since the window moved. Drawn empty until it does. */
    int index;
    char text[TORIRS_CHROME_INPUT_MAX];
};

/** Call-scoped input to ToriRSChrome_CodeSetLineSpans. */
struct ToriRSChromeSpanInput
{
    int start;
    int len;
    uint32_t color;
};

/** One highlight span of a CODE widget's line. */
struct ToriRSChromeSpan
{
    /** Owning widget handle, -1 for a free entry. */
    int owner;
    int line;
    int start;
    int len;
    uint32_t color;
};

enum ToriRSChromeGraphItemKind
{
    TORIRS_CHROME_GRAPH_RECT = 0,
    TORIRS_CHROME_GRAPH_RECT_OUTLINE,
    TORIRS_CHROME_GRAPH_LINE,
    TORIRS_CHROME_GRAPH_TEXT,
    /**
     * A host-rendered picture stretched over the box: `scene_id` names a
     * scene sprite the host registered (the square picker's world map). The
     * chrome stays a non-rasteriser, as with MODELVIEW: it emits a SPRITE
     * prim carrying the id. Never hit-tested. The DOM executor receives the
     * id in the item's value and draws it from the `graph.image` envelope
     * the host sent under that id (src/plugin_chrome/HOST_BRIDGE.md), on a
     * canvas under the well's other items; nothing until one came.
     */
    TORIRS_CHROME_GRAPH_IMAGE,
};

/** One drawn item of a GRAPH well, in well-local logical pixels. */
struct ToriRSChromeGraphItem
{
    /** enum ToriRSChromeGraphItemKind. */
    int kind;
    /** RECT: the box. LINE: from (x, y) to (x + w, y + h). TEXT: x, baseline y. */
    int x;
    int y;
    int w;
    int h;
    uint32_t color;
    /** Hit key of a rect, 0 for none. Topmost (last listed) keyed rect wins. */
    int key;
    /** IMAGE: the scene sprite drawn into the box, and its transparency
     *  (0 opaque .. 255 invisible, the prim's sense). */
    int scene_id;
    int trans;
    char text[TORIRS_CHROME_GRAPH_TEXT_MAX];
};

/** Rows the open dropdown list shows at once; longer lists scroll. Chosen so a
 *  palette of several hundred entries stays inside TORIRS_CHROME_MAX_PRIMS.
 *  A VALUE list's ceiling: a menu (ToriRSChrome_MenuDrop) shows as many of
 *  its rows as the surface holds. */
#define TORIRS_CHROME_DROPDOWN_ROWS 10

/** Editing keys ToriRSChrome_KeyEdit understands. Printable input goes through
 *  ToriRSChrome_KeyChar so ui/ never has to own a keymap. */
enum ToriRSChromeKey
{
    TORIRS_CHROME_KEY_NONE = 0,
    TORIRS_CHROME_KEY_BACKSPACE,
    TORIRS_CHROME_KEY_DELETE,
    TORIRS_CHROME_KEY_LEFT,
    TORIRS_CHROME_KEY_RIGHT,
    TORIRS_CHROME_KEY_HOME,
    TORIRS_CHROME_KEY_END,
    TORIRS_CHROME_KEY_ENTER,
    TORIRS_CHROME_KEY_ESCAPE,
    /**
     * Up and down a line. Meaningful only in a TEXTAREA -- a one-line field
     * has nowhere to go -- but reported unconditionally by the platform, so
     * the two kinds do not need separate key routing.
     *
     * Appended rather than slotted beside LEFT/RIGHT: enum ToriRSChromeAuxKey's
     * twin in platform/platform_window.h is pinned to this one value for value,
     * and inserting in the middle would renumber every key the platform reports.
     */
    TORIRS_CHROME_KEY_UP,
    TORIRS_CHROME_KEY_DOWN,
};

struct ToriRSChromeWidget
{
    int kind;
    int panel;
    int next;
    /** 0 = use the theme colour for this widget kind. */
    uint32_t color;
    int checked;
    int caret;
    /** LISTROW: draw and hit-test the settings affordance. A row without one
     *  is a name and a switch, and its whole width toggles. */
    int row_action;
    /** LISTROW: this row has no switch at all -- the thing it names has one
     *  state. With row_action set it is the essential management shape; without
     *  row_action it is a semantic navigation row whose `text` is the optional
     *  secondary summary. @see ToriRSChrome_ListRowLocked and
     *  ToriRSChrome_ActionRow. */
    int row_locked;
    /**
     * BUTTON: the control is present but cannot be used right now.
     *
     * Drawn in the dim ink a disabled dropdown row already uses, and skipped
     * by the activation path -- the same two halves the structured select's
     * `enabled` has. Not `hidden`, because the two say different things: a
     * hidden row is one the page does not have, and a page whose Save button
     * vanished while an edit was staged reads as a page that lost the
     * command. A disabled one says the command exists and is unavailable.
     */
    int disabled;
    /** TORIRS_CHROME_W_LABEL only: enum ToriRSChromeLabelStyle. */
    int label_style;
    /** TEXTAREA: visible lines of the box, before it scrolls. Part of the
     *  widget's SHAPE, so it rides the ADD command and never changes after. */
    int rows;
    /** Resolved by Build; absolute screen pixels. */
    int x;
    int y;
    int w;
    int h;
    char label[TORIRS_CHROME_LABEL_MAX];
    char text[TORIRS_CHROME_INPUT_MAX];

    /**
     * DROPDOWN options. BORROWED, not copied — the array and the strings it
     * points at must outlive the widget.
     *
     * Borrowed rather than copied because the lists this exists for are
     * palettes: every underlay in the cache, every loc name in a search. Those
     * are hundreds of entries the caller already holds, and copying them into a
     * fixed-size POD would either cap the palette or make this module allocate,
     * and it deliberately never allocates.
     */
    char const* const* options;
    int option_count;
    /** Non-zero selects the copied structured-option pool instead of options. */
    int structured_options;
    int structured_option_first;
    char selected_value[TORIRS_CHROME_SELECT_VALUE_MAX];
    /**
     * Hash of the bounded option text last presented through a list setter.
     *
     * The list remains borrowed, but its pointer is not its value: callers
     * commonly refill a stable pointer array and stable character buffers.
     * Keeping this small content snapshot lets the setter recognize that
     * mutation without copying an entire palette into the model.
     */
    uint64_t options_hash;
    /** Index into `options`, or -1 for "nothing chosen". COLORPICK: the packed
     *  HSL16 value instead -- a colour IS a selection out of the revision's
     *  palette, so it rides the field the mutation journal already records
     *  and announces
     *  (WIDGET_SELECTED / INTENT_PICK) rather than adding a second one. */
    int selected;
    /** MODELVIEW: the box size and the host-rendered scene sprite (0 none). */
    int view_w;
    int view_h;
    int view_scene_id;
    /** MODELVIEW: the sprite's size when the host stated it
     *  (ToriRSChrome_ModelViewSetSprite): it is then drawn centred in the
     *  well, clipped to it; 0 draws it at the well's top-left. */
    int view_sprite_w;
    int view_sprite_h;
    /**
     * The row's width in its panel's content column, set by layout for every
     * row the panel shows -- INCLUDING one scrolled out of the window, whose
     * hit box (`w`) is zeroed. A custom well's coordinates are its own, not
     * the window's: an external presenter (the browser page, a native
     * custom view) lays the page out itself and reports a click on a well
     * this model has scrolled out of its floating window. Bounding that
     * click by `w` refused every well below the window's fold (Quest
     * Helper's quest list in the browser, live 2026-11-20). 0 for a row the
     * panel does not show at all (hidden, another tab, a collapsed panel).
     */
    int content_w;
    /** CUSTOM: the visible intersection of its inner drawing region and the
     * panel's current content clip. Cleared when the row is offscreen. */
    int custom_clip_x;
    int custom_clip_y;
    int custom_clip_w;
    int custom_clip_h;
    /**
     * Dropdown-as-menu: the closed state is just the label, opening clears
     * `selected` so choosing the same row twice still reads as a fresh choice,
     * and the caller treats each activation as a command rather than a value.
     */
    int menu_mode;
    /** Skipped by layout, drawing and hit testing. For panels whose row set
     *  depends on state -- the tool panel shows only the active tool's
     *  inputs -- so the alternative to this flag is rebuilding the panel's
     *  widgets every switch, which invalidates every held handle. */
    int hidden;
    /**
     * Which tab of the owning panel this row belongs to, or -1 for "every tab".
     *
     * Separate from `hidden` rather than folded into it because the two answer
     * to different owners: `hidden` is the CALLER's decision about one widget,
     * `tab` is the panel's decision about a whole group. A row that is on an
     * inactive tab AND hidden by its owner must come back hidden when its tab
     * is selected again, which a single flag cannot express.
     *
     * -1 (the "every tab" case) is also what a panel with no tab strip gives
     * every row, so the untabbed panel needs no special case anywhere.
     */
    int tab;
    /**
     * Monotonic id, distinct for every widget this instance has ever created.
     *
     * A HANDLE is not an identity: the free list recycles them, so handle 5
     * removed and handle 5 added are two different widgets wearing one number.
     * An executor shadow keyed only by handle would then see "widget 5, still
     * a checkbox, still on panel 0" and retain the old DOM node even though
     * the row was replaced. The visible symptom is a rebuilt panel whose rows
     * come out in the order they were FIRST created rather than their current
     * order.
     *
     * Never reused, never reset by a panel clear: it only ever has to be
     * comparable and distinct.
     */
    int serial;
    /** Identity an external semantic model assigned this presentation node.
     * Zero uses `serial`; nonzero is emitted on WIDGET_ADD and fences every
     * browser intent without replacing the chrome's own allocator id. */
    uint32_t intent_serial;
    /** First visible row while the list is open. */
    int scroll;

    /* ---- the editor widgets (TREE .. GRAPH) ----------------------------
     *
     * One numeric block every new kind reads its own way, so the executor
     * stream needs ONE command for all of it (TORIRS_CHROME_CMD_WIDGET_VALUE:
     * value = ivalue, x = imin, y = imax, w = istep, h = iaux) rather than a
     * command per kind. Each kind's doc comment says which it uses.
     */
    int ivalue;
    int imin;
    int imax;
    int istep;
    /** Shape, never changed after the add: TREE depth, RADIO group. */
    int iaux;
    /** VLIST/CODE: the first of this widget's `rows` pool slots, -1 none. */
    int vrow_first;
    /** VLIST cells (ToriRSChrome_VListCells): the cell the last pick landed
     *  on, 0 the row body, n the n-th keycap. */
    int vlist_cell;
    /** VLIST/CODE/TEXTAREA: the part of a row a two-finger pan has moved and
     *  no whole row has taken yet, surface px (ToriRSChrome_Gesture). Model
     *  state only: nothing draws it. */
    int pan_rem;
    /** GRAPH: this well's items are graph_items[first .. first + count). */
    int graph_first;
    int graph_count;
    /** GRAPH: content hash of the items as of the last GraphEnd, so a host
     *  that restates the same picture records nothing. */
    uint64_t graph_hash;
    /** GRAPH: drawn with no fill and no border, exactly as tall as asked
     *  (ToriRSChrome_GraphSetBare): a strip of the host's own controls, not
     *  a picture in a frame. */
    int graph_bare;
    /** GRAPH: the well uses the wheel itself (ToriRSChrome_GraphSetWheel):
     *  a map that zooms, a grid of tiles that pages. 0, the default, leaves
     *  the wheel to the panel when the panel has rows to scroll. */
    int graph_wheel;
    /** Bumped whenever row texts, spans or graph items really changed; the
     *  executor shadow compares it rather than the pools themselves. */
    uint32_t rows_rev;
    /** Hover text, shown after TORIRS_CHROME_TOOLTIP_DELAY_MS. "" for none
     *  (an ICONBUTTON falls back to its label). */
    char tooltip[TORIRS_CHROME_LABEL_MAX];
    /**
     * BUTTON: the keycap drawn right-aligned inside the plate. ICONBUTTON: the
     * badge in the icon box's bottom-right corner. "" for none; every other
     * kind leaves it empty (@see ToriRSChrome_ButtonSetChord).
     *
     * One field for the two kinds because it is one thing -- the chord of the
     * action the control runs -- drawn the way each control has room for.
     */
    char chord[TORIRS_CHROME_CHORD_MAX];
    /**
     * The chord the tooltip ends with, as a keycap after the text. "" falls
     * back to `chord` on a BUTTON or ICONBUTTON, so a control that wears its
     * chord says it in its tooltip too without the host stating it twice.
     */
    char tooltip_chord[TORIRS_CHROME_CHORD_MAX];
    /** A string handed to this widget was cut to fit and that was logged --
     *  once per widget serial, so a page rebuilt every frame says it once. */
    int truncation_logged;
    /**
     * BUTTON: the last Build drew the caption elided ("Re...") because it did
     * not fit the plate or the room its keycap leaves. The tooltip then leads
     * with the caption whole ("Redo: Redo the step undone last"), or is the
     * caption alone when the button has no tip of its own, so what the plate
     * cut is always one hover away (@see ToriRSChrome_TooltipText).
     */
    int caption_cut;
    /** BUTTON: the plate takes the row's whole width, not the label column's
     *  (@see ToriRSChrome_ButtonSetFill). */
    int button_fill;
    /**
     * ICONBUTTON: the icon it draws under a theme with an icon face, a
     * TORIRS_CHROME_ICON_* string (one byte and its terminator); "" for none,
     * and then the skin slot in `ivalue` is all it has
     * (@see ToriRSChrome_IconButtonSetGlyph). Model state: a DOM presentation
     * draws the skin art either way.
     */
    char glyph[4];
    /** LABEL: a group's caption (@see ToriRSChrome_LabelSetCaption). */
    int caption;
    /**
     * VLIST/CODE: the pool slots this widget reserved when it was made. `rows`
     * is how many of them it shows now, 1..`vrow_cap`
     * (@see ToriRSChrome_VListSetRows).
     */
    int vrow_cap;
};

/** Which of a widget's strings a truncation record is about. */
enum ToriRSChromeTruncField
{
    TORIRS_CHROME_TRUNC_LABEL = 1,
    TORIRS_CHROME_TRUNC_TEXT,
    TORIRS_CHROME_TRUNC_TOOLTIP,
    TORIRS_CHROME_TRUNC_CHORD,
    TORIRS_CHROME_TRUNC_TOOLTIP_CHORD,
};

/**
 * One string a setter cut to fit its buffer (the workbench contract's R2: a
 * truncation is never silent).
 *
 * Recorded once per widget serial, the same once the stderr line is printed,
 * so a page rebuilt every frame with the same 300-byte label says it once.
 * The record is a copy: the widget may be gone by the time the host drains
 * it, which `serial` lets the host tell.
 */
struct ToriRSChromeTruncation
{
    int widget;
    int serial;
    /** enum ToriRSChromeWidgetKind of the widget when it was cut. */
    int widget_kind;
    /** enum ToriRSChromeTruncField. */
    int field;
    /** Bytes kept (the buffer less its terminator) and bytes handed over. */
    int kept;
    int length;
    /** The first bytes of what was handed over, terminated. */
    char head[TORIRS_CHROME_TRUNCATION_HEAD];
};

/** The edges a panel resize moves (ToriRSChrome::resize_edges). */
enum
{
    TORIRS_CHROME_EDGE_LEFT = 1,
    TORIRS_CHROME_EDGE_TOP = 2,
    TORIRS_CHROME_EDGE_RIGHT = 4,
    TORIRS_CHROME_EDGE_BOTTOM = 8,
};

struct ToriRSChromePanel
{
    int style;
    int visible;
    /**
     * The panel carries its own Close button in its title bar.
     *
     * OPT-IN, and that is the point. Most panels here are developer tools
     * toggled by a hotkey, and a close box on one is chrome that duplicates a
     * key nobody has trouble finding. The plugin window is the opposite case:
     * it is the one panel a PLAYER uses, it is reached by a sidebar button
     * rather than a key, and in the CS2 presentation -- where it is a column
     * of game components with no window furniture of its own -- there was no
     * way to shut it at all. It opened and stayed open.
     *
     * ONE button, and it does one thing. There was an Ok beside it that
     * committed the page's Save row on the way out; it is gone, along with the
     * `confirm_widget` that told it what to fire. A window's title bar is where
     * a user looks for the way OUT, not for a second copy of a control the page
     * already carries -- and a page that stages edits carries Save and Revert
     * as rows, where they are labelled and can be found.
     */
    int closable;
    /**
     * The panel carries a Pop out button in its title bar, just left of its
     * Close (or at the right end when it has none). OPT-IN like `closable`.
     *
     * Pressing it does NOT hide the panel: what popping out means is the
     * host's business (the map editor opens the panel in a window of its
     * own and hides it here only once that window was asked for), so the
     * press is latched for ToriRSChrome_TakePopOut and nothing else.
     */
    int poppable;
    /**
     * The panel carries a Dock button in its title bar: left of its Pop out,
     * else left of its Close, else at the right end. OPT-IN like `poppable`,
     * and as inert: what docking means is the host's (a popped-out editor
     * window asks its leader to show the panel again and exits, workbench
     * step 6.0b, design #workbench "Every panel pops out"), so the press is
     * latched for ToriRSChrome_TakeDock and nothing else.
     */
    int dockable;
    /**
     * Draw a resize grip in the bottom-right corner and let it be dragged.
     *
     * Both axes. The origin stays put and the dragged corner follows the
     * cursor, so a resize never moves the panel.
     *
     * A hand-set height overrides content sizing. Rows that fall past the
     * bottom are DROPPED unless the panel is scrollable -- not drawn, and not
     * clickable either (dbg_build_window zeroes their hit boxes, so a panel
     * cannot take clicks on rows nobody can see). @see ToriRSChromePanel::scrollable
     * for the other answer.
     */
    int resizable;
    /**
     * Wear the interfaces' nine-slice border instead of the minimenu's rails.
     *
     * The frame the gameframe's popout strip draws around the panels mounted
     * in it (TORIRS_CHROME_SKIN_FRAME_TOP_LEFT and its eight siblings). A
     * framed panel keeps its title bar -- inset by the frame -- and drops the
     * bottom rule and the two side rails, because those ARE the border it now
     * has one of.
     *
     * Opt-in rather than a property of the window style, and both of the
     * reasons are live in this tree at once: a floating developer panel wants
     * the minimenu's rails so it reads as a menu beside a real minimenu, and a
     * panel mounted inside something that already draws a frame (the strip)
     * must not draw a second one inside the first.
     *
     * Ignored on a build whose skin carries no frame -- see
     * dbg_panel_is_framed, which is what keeps the LAYOUT honest too: a panel
     * that reserved three pixels for a border it cannot draw would sit its
     * content in from an edge that is not there.
     */
    int framed;
    /**
     * Rows past the bottom scroll into view instead of being dropped.
     *
     * The panel grows a bar down its right edge whenever its content is taller
     * than its view, and the wheel over the panel moves it. Off is still the
     * default and still drops: a menu popup sized to its own rows has no
     * overflow to scroll, and a bar on it would be chrome that can never do
     * anything.
     *
     * Only meaningful with a hand-set or dragged height -- a content-sized
     * panel is exactly as tall as its rows, so there is never anything below
     * the fold to reach.
     */
    int scrollable;
    /** Rows scrolled past, in pixels. Clamped by Build to the content that
     *  actually overflows, so shrinking a panel can never strand it. */
    int scroll_y;
    /**
     * Resolved by Build: where the scroll window starts on screen, the total
     * height of the rows inside it, and the height of the window onto them.
     *
     * Held rather than recomputed because the bar's draw, its hit test and its
     * drag all need the same three numbers, and deriving them separately from
     * the header/footer/strip metrics is how a grip ends up landing somewhere
     * different depending on who asked.
     */
    int content_y;
    int content_h;
    int view_h;
    /**
     * Which tab of this panel's strip is showing. 0 until something selects
     * another, which is also the right answer for a panel with no strip.
     */
    int active_tab;
    /**
     * Tab that ToriRSChrome_PanelBeginTab stamps onto every widget added next,
     * or -1 for "every tab".
     *
     * Builder state rather than an argument on all nine widget constructors:
     * a tab's contents are added as a run, and threading the same constant
     * through every call in that run is where the one typo puts a row on the
     * wrong tab. Reset by PanelClearWidgets, since a cleared panel is about to
     * be rebuilt from the top.
     */
    int build_tab;
    int x;
    int y;
    /** 0 = size to content. A grip drag writes the width it lands on here. */
    int fixed_w;
    /** 0 = size to content. A grip drag writes the height it lands on here. */
    int fixed_h;
    /** Resolved by Build. */
    int w;
    int h;
    int dirty;
    /** Every pending mutation is paint-only. Cleared by any structural/layout
     * dirty, so Build may safely keep damage to the rows already accumulated. */
    int paint_only_dirty;
    /** Bounds as of the last Build, for the damage union. */
    struct ToriRSChromeRect last_rect;
    int first_widget;
    int last_widget;
    char title[TORIRS_CHROME_LABEL_MAX];
    /**
     * Takes pointer and keyboard until it closes. @see ToriRSChrome_PanelSetModal.
     * `modal_centred` keeps it centred on the surface until it is dragged.
     */
    int modal;
    int modal_centred;
    /** enum ToriRSChromeDock, and the docked extent (width for LEFT/RIGHT,
     *  height for TOP/BOTTOM) in chrome pixels. `dock_min` floors a splitter
     *  drag. */
    int dock;
    int dock_size;
    int dock_min;
    /**
     * Set when the user ends a drag or a resize that changed this panel's box
     * (ToriRSChrome_MouseUp); never cleared by the chrome. A host that lays
     * its windows out itself reads it as "leave this one where it was put"
     * and clears it when it takes the layout back (the editor's Reset layout).
     */
    int user_placed;
    /**
     * Maximised (ToriRSChrome_PanelMaximise): drawn after every other
     * non-modal panel of its LAYER and hit before them, so it sits over the
     * lot -- on a chrome that states no layer, over every panel that is not a
     * dialog, as it always did; a floating window or an always-on-top bar
     * stays over a maximised docked one. The box it had before is kept below
     * and ToriRSChrome_PanelRestore puts it back. A title drag or an edge
     * resize that moves past the slop restores it first.
     */
    int maximised;
    /** The drawn box when it was maximised (what a restore-for-drag sizes
     *  the grab by), and the fields the restore puts back. */
    struct ToriRSChromeRect restore_rect;
    int restore_x;
    int restore_y;
    int restore_fixed_w;
    int restore_fixed_h;
    int restore_user_placed;
    int restore_scrollable;
    /**
     * The panel is a FRAME around something the host draws under it: the
     * title bar, the border rails and the grip are drawn and take the
     * pointer, the body is neither painted nor hit -- a press, a wheel or a
     * hover there falls through to whatever is below (the next panel down,
     * or the host's own view). The map editor's World panel is one: its body
     * is the 3D view. @see ToriRSChrome_PanelSetHollow, ToriRSChrome_PanelBodyRect.
     */
    int hollow;
    /**
     * Collapsed to its title bar (ToriRSChrome_PanelSetCollapsed): the panel
     * is exactly its header block -- the border, the title bar and the
     * separator -- and nothing below it is built, drawn or hit: no rows, no
     * tab strip, no scroll bar, no grip. A host that stacks panels in a
     * column (the map editor's compact dock) collapses the ones that do not
     * fit and expands one on a title click (ToriRSChrome_TakeTitleClick).
     * The title bar still drags, closes and pops out as before.
     */
    int collapsed;
    /**
     * ATTACHED under another panel (ToriRSChrome_PanelAttach), or -1.
     *
     * The box of an attached panel is DERIVED from its parent's at every
     * Build, before anything is laid out: the parent's left edge and width,
     * its top on the parent's bottom. The two are one piece of furniture --
     * the map editor's panel groups are this, the frame (title bar and tab
     * strip) the parent and the shown member's window the child -- and
     * deriving the child here, inside the Build, is what keeps them one: a
     * host that moved the child to follow the parent on its own tick did so
     * a frame after the drag had moved the parent, so the strip ran ahead of
     * the window under it on every drag frame.
     *
     * The pair is also one piece to the gestures: an edge or corner of either
     * resizes the compound (the parent's x and width, the child's height), a
     * drag of the parent's title carries both, a maximise of either maximises
     * the compound (the parent at the top of the area, the child taking the
     * rest), and the snap works on the compound's outline. The parent's
     * `user_placed` is what a drag or resize of either sets.
     * @see ToriRSChrome_PanelAttach, ToriRSChrome_PanelExtent.
     */
    int attach_to;
    /** Maximised as a compound: the area's height (ToriRSChrome_PanelMaximise),
     *  of which the child takes what the parent leaves at every Build. */
    int maximise_h;
    /**
     * TORIRS_CHROME_LAYER_*: where the panel is stacked, for the drawing and
     * for every hit test alike (ToriRSChrome_PanelSetLayer). 0 by PanelAdd.
     *
     * A compound (ToriRSChrome_PanelAttach) is ONE window in the order: both
     * of its panels take the ROOT's layer and raise serial, so the strip and
     * the window under it can never be separated by a panel between them. An
     * attached panel's own two fields wait until it is detached.
     */
    int layer;
    /**
     * When the panel was last raised inside its layer, off
     * ToriRSChrome::raise_serial: the larger is drawn later and hit first.
     * 0 until raised, and always 0 on TORIRS_CHROME_LAYER_BASE, where the
     * array's order is the order (@see ToriRSChrome_PanelRaise).
     */
    int raise_serial;
};

/** Internal retained-model event kinds consumed by ToriRSChromeSync_Run. */
enum ToriRSChromeChangeKind
{
    TORIRS_CHROME_CHANGE_PANEL = 1,
    TORIRS_CHROME_CHANGE_WIDGET,
    TORIRS_CHROME_CHANGE_WIDGET_REMOVE,
    TORIRS_CHROME_CHANGE_PANEL_CLOSE,
    TORIRS_CHROME_CHANGE_CHECK_STYLE,
    /** The chrome scale moved (ToriRSChrome_SetScaleQ): TORIRS_CHROME_CMD_SCALE. */
    TORIRS_CHROME_CHANGE_SCALE,
};

/* Property masks recorded with PANEL events. */
#define TORIRS_CHROME_CHANGE_PANEL_LIFECYCLE (1u << 0)
#define TORIRS_CHROME_CHANGE_PANEL_TITLE (1u << 1)
#define TORIRS_CHROME_CHANGE_PANEL_RECT (1u << 2)
#define TORIRS_CHROME_CHANGE_PANEL_TAB (1u << 3)
/** Modal flag or dock edge/size. */
#define TORIRS_CHROME_CHANGE_PANEL_MODE (1u << 4)
#define TORIRS_CHROME_CHANGE_PANEL_ALL                                            \
    (TORIRS_CHROME_CHANGE_PANEL_LIFECYCLE | TORIRS_CHROME_CHANGE_PANEL_TITLE |   \
     TORIRS_CHROME_CHANGE_PANEL_RECT | TORIRS_CHROME_CHANGE_PANEL_TAB |          \
     TORIRS_CHROME_CHANGE_PANEL_MODE)

/* Property masks recorded with WIDGET events. */
#define TORIRS_CHROME_CHANGE_WIDGET_ADD (1u << 0)
#define TORIRS_CHROME_CHANGE_WIDGET_LABEL (1u << 1)
#define TORIRS_CHROME_CHANGE_WIDGET_TEXT (1u << 2)
#define TORIRS_CHROME_CHANGE_WIDGET_COLOR (1u << 3)
#define TORIRS_CHROME_CHANGE_WIDGET_CHECKED (1u << 4)
#define TORIRS_CHROME_CHANGE_WIDGET_HIDDEN (1u << 5)
#define TORIRS_CHROME_CHANGE_WIDGET_SELECTED (1u << 6)
#define TORIRS_CHROME_CHANGE_WIDGET_OPTIONS (1u << 7)
#define TORIRS_CHROME_CHANGE_WIDGET_FOCUS (1u << 8)
#define TORIRS_CHROME_CHANGE_WIDGET_HEIGHT (1u << 9)
#define TORIRS_CHROME_CHANGE_WIDGET_IDENTITY (1u << 10)
/** ivalue/imin/imax/istep (the editor widgets' numeric state). */
#define TORIRS_CHROME_CHANGE_WIDGET_VALUE (1u << 11)
/** VLIST/CODE row texts and spans, or GRAPH items (rows_rev moved). */
#define TORIRS_CHROME_CHANGE_WIDGET_ROWS (1u << 12)
/** Hover text, or the chord the tooltip ends with. */
#define TORIRS_CHROME_CHANGE_WIDGET_TOOLTIP (1u << 13)
/** A BUTTON's keycap or an ICONBUTTON's badge. */
#define TORIRS_CHROME_CHANGE_WIDGET_CHORD (1u << 14)
#define TORIRS_CHROME_CHANGE_WIDGET_ALL ((1u << 15) - 1u)

/**
 * One changed retained node, not a rendered command.
 *
 * Values are deliberately read from the authoritative model when drained, so
 * repeated writes coalesce to the final value without copying strings into the
 * queue. `serial` fences a recycled widget handle; remove events retain the
 * old panel/identity after the widget slot itself has been cleared.
 */
struct ToriRSChromeChange
{
    int kind;
    int panel;
    int widget;
    int serial;
    uint32_t flags;
    /** Previous journal entry for this panel, stored as index + 1 (zero none).
     * This makes whole-panel invalidation proportional to that panel's own
     * pending mutations rather than a scan of the global journal. */
    int next_panel_change;
};

struct ToriRSChrome
{
    struct ToriRSChromeTheme theme;
    /**
     * The baked TIER the scale reads its bitmaps from,
     * TORIRS_CHROME_SCALE_MIN..MAX: ToriRSChrome_ScaleTier(scale_q). Equal to
     * the scale itself at q = 4, 8, 12, which is every value it had before the
     * scale became a rational; between them it is the tier ABOVE, never a
     * multiplier. Layout reads `scale_q`. Init sets 1.
     */
    int scale;
    /** The chrome scale in quarter units, TORIRS_CHROME_SCALE_Q_MIN..MAX: every
     *  layout metric goes through ToriRSChrome_ScalePx(scale_q, ...). Init
     *  sets 4. */
    int scale_q;
    /**
     * What a DOM presentation zooms its 1x page by: TORIRS_CHROME_CMD_SCALE
     * says page_scale_q / 4 device pixels per chrome pixel, over the
     * page_density_percent / 100 device pixels per CSS pixel the page's
     * browser already applies (its devicePixelRatio). 0 / 100 by Init, which
     * is "scale_q / 4, on a page with no density of its own" -- the stream a
     * host that never calls ToriRSChrome_SetPageScale always had.
     * @see ToriRSChrome_SetPageScale.
     */
    int page_scale_q;
    int page_density_percent;
    /**
     * Text rendering: 0 = bitmap at whole scales (the baked 1x / 2x / 3x
     * faces at q = 4, 8, 12; the synthesized vector face between them), 1 =
     * smooth always (the vector face at every scale). Not a layout input --
     * every advance is the same either way -- so it dirties nothing; a DOM
     * hears it with the SCALE command. Init sets 0.
     * @see ToriRSChrome_SetTextSmooth.
     */
    int text_smooth;
    /**
     * enum ToriRSChromeCheckStyle: which boolean art every checkbox and roster
     * switch in this instance wears. Init sets TICK.
     *
     * A LAYOUT input and not only a palette one -- the two arts are 17 and 18
     * wide -- so changing it dirties every panel, the same way SetScale does.
     */
    int check_style;
    /** The drawable surface, for the popups that must fold up into it.
     *  0 = unstated. @see ToriRSChrome_SetSurface. */
    int surface_w;
    int surface_h;
    struct ToriRSChromePanel panels[TORIRS_CHROME_MAX_PANELS];
    int panel_count;
    /**
     * The widget slots, `widget_capacity` of them, made by the first widget
     * this chrome declares and freed by ToriRSChrome_Free. NULL until then: a
     * chrome nothing ever declares into (the plugin window with plugins off)
     * costs nothing. Made at full capacity, never grown, so a pointer into it
     * stays good for the chrome's life. Through the storage hook when one is
     * set (ToriRSChrome_SetStorage; the client's is ToriMem's UI group).
     */
    struct ToriRSChromeWidget* widgets;
    /** Slots `widgets` holds, or will: 0 = TORIRS_CHROME_MAX_WIDGETS. Set
     *  before the first declaration (ToriRSChrome_SetCapacity). */
    int widget_capacity;
    /** TORIRS_CHROME_SELECT_OPTIONS_MAX options, made by the first structured
     *  select (58 KB). Like every pool below that says "made by", it is made
     *  through the storage hook and freed by ToriRSChrome_Free: a chrome
     *  nothing declares into -- the dev overlay of a client that shows no
     *  developer panel -- holds none of them. */
    struct ToriRSChromeSelectOption* select_options;
    int select_option_count;
    /** Sum of option_count for every live non-structured option widget. */
    int legacy_option_count;
    /** High-water mark of the widget array, NOT the number of live widgets:
     *  removed slots below it are on the free list. */
    int widget_count;
    /** Next ToriRSChromeWidget::serial to hand out. */
    int next_serial;
    /**
     * Pending semantic mutations for the single bound presentation.
     *
     * Mutators append or coalesce here when (and only when) the retained value
     * really changes. An executor tick therefore costs O(change_count), while
     * the overwhelmingly common idle tick is one count test. The queue is
     * cleared only after a successful drain or a full catch-up snapshot.
     */
    /** Made by the first push: 2 x widget_capacity + 2 x the panel cap + 16
     *  entries, at most TORIRS_CHROME_MAX_CHANGES (197 KB). */
    struct ToriRSChromeChange* changes;
    int change_count;
    /** Queue capacity was exceeded; the next executor tick must snapshot. */
    int change_lost;
    /**
     * O(1) coalescing indexes. Values are journal indexes plus one; zero means
     * no pending refresh. A widget entry is additionally fenced by its serial,
     * so recycling a handle cannot merge two retained identities.
     */
    int change_pending_panel[TORIRS_CHROME_MAX_PANELS];
    /** TORIRS_CHROME_MAX_WIDGETS entries, indexed by widget handle: made with
     *  `widgets`. */
    int* change_pending_widget;
    int change_pending_check_style;
    int change_pending_scale;
    /** Per-panel journal chains, again as indexes plus one. */
    int change_panel_head[TORIRS_CHROME_MAX_PANELS];
    /**
     * Head of the removed-slot list, chained through ToriRSChromeWidget::next, or -1.
     *
     * A free list rather than compaction because handles are the caller's
     * addresses: compacting would renumber every widget above the hole and
     * silently repoint every handle anyone still holds. Recycling a slot can
     * only ever surprise a caller that kept a handle to something it removed,
     * and TORIRS_CHROME_W_FREE plus dbg_valid_widget catch that case until the slot
     * is actually reused.
     */
    int free_widget;
    /** The display list, `prim_capacity` entries, made by the first prim
     *  built -- as `widgets`, never grown, freed by ToriRSChrome_Free. */
    struct ToriRSChromePrim* prims;
    /** 0 = TORIRS_CHROME_MAX_PRIMS. @see widget_capacity */
    int prim_capacity;
    /** The most prims one build has held: what a capacity has to cover
     *  (ToriRSChrome_Usage). `widget_count` is the widgets' own high water. */
    int prim_peak;
    /** The hook `widgets` and `prims` are made and freed through; NULL fn =
     *  the C library's (a test's chrome). @see ToriRSChrome_SetStorage */
    void* (*storage_alloc)(size_t bytes, void* user);
    void (*storage_free)(void* block, void* user);
    void* storage_user;
    int prim_count;
    /** Where the overlay prims begin -- the open dropdown list, the colour
     *  popup, the tooltip, built after every panel -- so a presenter that
     *  draws more over the panels (a plugin page's custom wells) puts it
     *  BEFORE this index and the popups stay on top. @see
     *  ToriRSChrome_OverlayPrimStart. */
    int overlay_prim_start;

    /**
     * Where a multiline field's wrapped lines live for the life of a build.
     *
     * A TEXT prim BORROWS its string (dbg_push_text stores the pointer), and a
     * wrapped line is not a string that exists anywhere: it is a SLICE of the
     * widget's value with no terminator of its own, and the byte after it
     * belongs to the next line. So each visible line is copied here,
     * NUL-terminated, and the prim points at the copy.
     *
     * A bump arena reset by Build rather than a buffer per widget, because
     * only the lines actually ON SCREEN are ever copied -- a 40-line list in a
     * four-line box costs four lines of scratch, the same way scrolling keeps
     * TORIRS_CHROME_MAX_PRIMS far below MAX_WIDGETS. Exhausting it stops the
     * copying and raises `overflow`, exactly as running out of prims does.
     */
    /** TORIRS_CHROME_WRAP_POOL bytes, made by the first wrapped line. */
    char* wrap_pool;
    int wrap_used;

    /**
     * Bit per enum ToriRSChromeSkinSlot the drawer actually has an image for:
     * bit (slot & 7) of byte (slot >> 3), sized from the slot count so no slot
     * shares a bit with another (a 64-bit mask aliased slots 64..68 onto
     * 0..4). Set it with ToriRSChrome_SetSkinAvailable, read it with
     * ToriRSChrome_SkinAvailable.
     *
     * The host sets this after it uploads the baked skin; 0 (the Init default)
     * means "no skin", and every skinned draw falls back to its flat form. So
     * the fallback is the state the module starts in rather than an error path
     * that has to be remembered -- a build with no skin module, or a host that
     * never uploads one, renders the flat chrome without anything special.
     */
    unsigned char skin_avail[(TORIRS_CHROME_SKIN_SLOT_COUNT + 7) / 8];
    /** Native size of the PANEL_BODY image, so the tiling loop can step by it.
     *  Set alongside skin_avail; ignored when that bit is clear. */
    int skin_tile_w;
    int skin_tile_h;

    /** Any panel needs relayout. Build clears it. */
    int dirty;
    /** Caret phase for the focused text input; the app drives the blink. */
    int caret_visible;
    /**
     * Panel being dragged by its header, or -1.
     *
     * Held as a panel handle rather than a pointer because the panel array is
     * the stable thing here -- and the grab offset is stored, not recomputed,
     * so the panel keeps the exact point it was picked up by instead of
     * snapping its corner to the cursor on the first move.
     */
    int drag_panel;
    int drag_grab_x;
    int drag_grab_y;
    /** Where the dragged panel was when it was picked up: a release that puts
     *  it back there is a click on the title, not a placement. */
    int drag_from_x;
    int drag_from_y;

    /**
     * Panel being resized by its grip, or -1.
     *
     * The two grabs are offsets from the CORNER being dragged, not from the
     * origin -- held, not recomputed, for the same reason the drag holds its
     * offset: recomputing snaps the corner to the cursor on the first move.
     */
    int resize_panel;
    int resize_grab_x;
    int resize_grab_y;
    /** The resized panel's box when the grip was taken (see drag_from_x). */
    int resize_from_w;
    int resize_from_h;
    /**
     * Which edges the resize moves (TORIRS_CHROME_EDGE_* bits): RIGHT|BOTTOM
     * for the grip, any edge or corner for a press on a resizable window's
     * border band. The new box is the box it was taken from (resize_from_*)
     * with each moved edge carried by the pointer's travel from the press.
     */
    int resize_edges;
    int resize_press_x;
    int resize_press_y;
    int resize_from_x;
    int resize_from_y;
    /** The attached child of `resize_panel` while a compound is resized (the
     *  box resize_from_* holds is then the compound's outline), else -1. */
    int resize_child;
    /**
     * The modifier keys down, TORIRS_CHROME_MOD_* bits, as the host last
     * told them (ToriRSChrome_SetModifiers; 0 for a host that never does).
     * Read at the press: Shift+Alt (Option) held, a press ANYWHERE on a
     * window panel picks the window up, title bar or not -- the way to move
     * a panel whose title bar is off the surface or under another panel. A
     * hollow panel's body included: the one press that does not fall through.
     */
    int mods;

    /**
     * The last press on a title bar (panel, chrome clock, where), for the
     * double-click: a second press on the same title within
     * TORIRS_CHROME_DOUBLE_CLICK_MS and TORIRS_CHROME_DOUBLE_CLICK_SLOP
     * chrome px of the first latches `title_double`
     * (ToriRSChrome_TakeTitleDoubleClick). -1 = none.
     */
    int title_press_panel;
    int64_t title_press_ms;
    int title_press_x;
    int title_press_y;
    int title_double;
    /** A press and release on one title bar that did not move the panel past
     *  the double-click slop: a click on the title, for
     *  ToriRSChrome_TakeTitleClick. -1 = none. */
    int title_click;

    /** Widget handles, -1 for none. */
    int focus;
    int hover;
    int press;
    /**
     * Last pointer position seen by MouseMove.
     *
     * Kept because `hover` names a WIDGET, and a tab strip is one widget made
     * of several targets: "which tab is under the cursor" cannot be answered
     * from a handle. Build reads it rather than taking a position argument, so
     * the hover highlight survives a rebuild triggered by anything else.
     */
    int hover_x;
    int hover_y;
    /**
     * The panel whose Close button is under the cursor, or -1.
     *
     * Held rather than derived at draw time, because it is what a repaint has
     * to be triggered BY. The button is not a widget -- it belongs to the
     * panel's chrome, so `hover` never names it -- and a build that reads the
     * pointer position but is never told the pointer moved simply does not run:
     * the pressed art would appear only on a frame something else had already
     * dirtied.
     */
    int hover_close_panel;
    /** The panel whose Pop out button is under the cursor, or -1 (held for
     *  the reason hover_close_panel is). */
    int hover_popout_panel;
    /** A poppable panel's Pop out was clicked: latched at release, drained by
     *  ToriRSChrome_TakePopOut. -1 = none. */
    int popout_requested;
    /** The panel whose Dock button is under the cursor, or -1, and a
     *  dockable panel's Dock clicked (ToriRSChrome_TakeDock): as the Pop out
     *  pair above. */
    int hover_dock_panel;
    int dock_requested;
    /** Latched by input, drained by ToriRSChrome_TakeActivated. -1 = none. */
    int activated;
    /** Set beside `activated` when a LISTROW's ACTION zone was what fired it,
     *  rather than its switch. */
    int activated_action;
    /** CUSTOM activation, in plugin-local logical coordinates. */
    int activated_custom;
    /**
     * That CUSTOM activation was a SECONDARY click, not a primary one.
     *
     * Its own flag beside `activated_custom` and not a second latch, because
     * the two are the same event with a different button and every fence the
     * primary one carries -- same widget for press and release, the region
     * clip, the generation and serial -- applies identically. A separate latch
     * would let a primary and a secondary click be live at once, which is a
     * state no pointer can be in.
     */
    int activated_menu;
    int activated_x;
    int activated_y;
    uint32_t activated_selection_generation;
    uint32_t activated_widget_serial;
    /** `activated_action` as it stood at the last TakeActivated, so a host can
     *  ask which kind of activation it just drained -- the drain clears the
     *  live flag, and asking after the drain is the only order a caller has. */
    int taken_action;
    int taken_custom;
    int taken_menu;
    int taken_x;
    int taken_y;
    uint32_t taken_selection_generation;
    uint32_t taken_widget_serial;
    /**
     * The dropdown whose list is open, or -1.
     *
     * ONE list for the whole overlay, not one per dropdown — the same shape the
     * cache's own settings panel uses, where interface 134 owns a single list
     * component that every dropdown borrows and repositions rather than each
     * shipping its own. It costs nothing per widget, it makes "only one list
     * can be open" true by construction instead of by bookkeeping, and the open
     * list draws after every panel so it is never buried under one.
     */
    int dropdown_open;
    /** Row of the open list under the pointer, or -1. List-local, not a widget
     *  handle: the rows are not widgets, they are a view on `options`. */
    int dropdown_hover_row;
    /**
     * Non-zero while the open list's scrollbar grip is being dragged.
     *
     * Held with the grab offset -- the pixels from the top of the grip to the
     * point it was picked up by -- for the same reason the panel drag holds
     * one: recomputing it every move snaps the grip's top to the cursor, which
     * reads as the list jumping the moment you touch the bar.
     */
    int dropdown_scroll_drag;
    int dropdown_scroll_grab;
    /**
     * The COLORPICK whose bar popup is open, or -1.
     *
     * Its own latch and not `dropdown_open`, even though only one popup can be
     * up at a time and sharing one would enforce that for free: the two popups
     * are different shapes with different hit tests, and a single latch would
     * make every `dropdown_open >= 0` site -- the scroll drag, the row hover,
     * the wheel, the dismiss-on-press -- have to ask which kind it was holding
     * first. Opening either closes the other, which is the part that actually
     * had to be true.
     */
    int colorpick_open;
    /**
     * Which bar of the open picker the pointer is dragging, or -1.
     *
     * A colour is picked by SWEEPING, not by clicking a cell: the whole point
     * of laying the three axes out as bars is that the preview follows the
     * pointer, and a press-move-release that only reported its endpoints would
     * make the bars a row of 128 tiny buttons instead. @see enum ToriRSChromeColorBar.
     */
    int colorpick_drag_bar;
    /**
     * Panel whose own scrollbar grip is being dragged, or -1.
     *
     * Its own state and not the dropdown's, because the two bars can be live in
     * the same instance -- a dropdown inside a scrolled panel -- and sharing one
     * drag latch would have a grip release cancel the other bar's drag. The grab
     * offset is held for the reason every other drag here holds one: recomputing
     * it snaps the grip's top to the cursor on the first move.
     */
    int scroll_panel;
    int scroll_grab;
    /**
     * Incremented every time Build actually rebuilt the display list.
     *
     * A host holding the prim array by pointer -- which is the whole retained
     * contract -- has no other way to ask "is what I copied last still what
     * this says". The prim COUNT is not that answer: an edit that replaces one
     * string with another of the same shape leaves the count identical and the
     * contents different, which is exactly the case a count-compare misses and
     * a serial does not.
     */
    int build_serial;
    /* ---- the editor widgets' pools and gestures ------------------------- */
    /** TORIRS_CHROME_VROW_POOL rows (102 KB), made by the first VLIST or
     *  CODE widget's reservation, every row free (owner -1). */
    struct ToriRSChromeVRow* vrows;
    struct ToriRSChromeSpan spans[TORIRS_CHROME_SPAN_POOL];
    int span_count;
    /** TORIRS_CHROME_GRAPH_ITEMS_MAX items (279 KB), made by the first. */
    struct ToriRSChromeGraphItem* graph_items;
    int graph_item_count;
    /** GRAPH between GraphBegin and GraphEnd, or -1. One at a time. */
    int graph_building;
    /** Where that graph's items were in the pool before GraphBegin took them
     *  out (-1: it had none). GraphEnd compares: the same picture listed
     *  again at another place still leaves the prims of the last Build
     *  pointing at the old one. */
    int graph_building_first;
    /** Queued gestures and edits, oldest first. @see ToriRSChrome_TakeEvent. */
    struct ToriRSChromeEvent events[TORIRS_CHROME_EVENT_MAX];
    int event_count;
    /** Set when an event did not fit; cleared by TakeEventOverflow. */
    int event_overflow;
    /** SLIDER whose knob is being dragged, or -1. */
    int slider_drag;
    /** GRAPH holding the primary button, or -1, and its last hovered key. */
    int graph_drag;
    int graph_hover;
    int graph_hover_key;
    /** Docked panel whose splitter is being dragged, or -1. */
    int split_panel;
    /**
     * Snapping for a dropped or resized floating panel, in chrome pixels
     * (ToriRSChrome_SetSnap). `snap_grid` 0 is off: the panel lands where it
     * was let go, as before.
     */
    int snap_grid;
    int snap_tolerance;
    /** Host clock as of the last ToriRSChrome_Tick, and when the current
     *  hover began on it (-1 = not yet stamped). */
    int64_t now_ms;
    int64_t hover_since_ms;
    /** Widget whose tooltip is up, or -1; the one the delay is timing, or -1;
     *  and the box it was last drawn in, so hiding it damages that box. */
    int tooltip_widget;
    int tooltip_candidate;
    struct ToriRSChromeRect tooltip_rect;
    /** Set beside `activated` when a TREE row's expander fired it. */
    int activated_expand;
    int taken_expand;
    /** Truncations not yet drained, oldest at `truncation_head`; and how many
     *  the ring overwrote since TakeTruncationsDropped last asked. */
    struct ToriRSChromeTruncation truncations[TORIRS_CHROME_TRUNCATION_RING];
    int truncation_head;
    int truncation_count;
    int truncation_dropped;

    /** The last raise serial handed out (ToriRSChromePanel::raise_serial). */
    int raise_serial;
    /**
     * The press that DISMISSED the open dropdown list is the chrome's, whole:
     * 1 from that press until its release, 2 from the release until the next
     * pointer event, 0 otherwise. While it is set ToriRSChrome_WantsPointer
     * answers 1 everywhere, so a click-away to close a menu selects, paints
     * and walks nothing in the view under it -- on the press, through a drag,
     * and on the frame of the release, whose own gates run after the chrome
     * has already handled the button (2026-11-09).
     */
    int dismiss_press;
    /**
     * The focused text field's content is ALL SELECTED
     * (ToriRSChrome_InputSelectAll). The whole selection model: the content
     * is drawn over a highlight, the next typed character or inserted text
     * replaces it, Backspace or Delete clears it, and a caret move, a click or
     * a change of focus drops the flag. Meaningful only while `focus` names a
     * TEXTINPUT, TEXTAREA or COLORPICK.
     */
    int select_all;
    /**
     * The last press in a one-line text field (widget, chrome clock, where),
     * for the double-click that selects its content: a second press in the
     * same field within TORIRS_CHROME_DOUBLE_CLICK_MS and
     * TORIRS_CHROME_DOUBLE_CLICK_SLOP chrome px. -1 = none.
     */
    int field_press_widget;
    int64_t field_press_ms;
    int field_press_x;
    int field_press_y;
    /**
     * The part of a pixel a precise scroll (ToriRSChrome_WheelFrame, a
     * touchpad's deltas) has moved a panel's content by and no whole pixel
     * has taken yet, in 1/256 px, and the panel it belongs to (-1 none): a
     * slow two-finger scroll sends less than a pixel an event.
     */
    int scroll_rem_q8;
    int scroll_rem_panel;

    /** Set by Build when a capacity limit truncated the display list. */
    int overflow;
    /** Union of what changed since the last DamageClear. w/h 0 = nothing. */
    struct ToriRSChromeRect damage;
};

/* ---- lifecycle ---------------------------------------------------------- */

/** Zero the model, install the default theme and set scale 1. No allocation. */
void
ToriRSChrome_Init(struct ToriRSChrome* ui);

/** `*dst = *src` for everything but the tables: theme, scale, skins and the
 *  rest of the configuration, with `dst` keeping its own storage hook,
 *  capacities and any tables it made, and no widgets or prims (a copied count
 *  would index tables that are `src`'s). For a second instance that must not
 *  drift from the first (the plugin window's, from the developer chrome). */
void
ToriRSChrome_CopyConfig(
    struct ToriRSChrome* dst,
    struct ToriRSChrome const* src);

/** Release what the chrome made (its widget slots and display list). A
 *  deallocator: a chrome that never made them, or was never initialised past
 *  a zero fill, is fine. ToriRSChrome_Init on a chrome that made them without
 *  this first leaks them. */
void
ToriRSChrome_Free(struct ToriRSChrome* ui);

/** How `widgets` and `prims` are made and freed. Before the first widget or
 *  prim; the client points it at ToriMem (DevOverlay_Create,
 *  PluginPanel_Create). Unset, the C library's calloc/free. */
void
ToriRSChrome_SetStorage(
    struct ToriRSChrome* ui,
    void* (*alloc_fn)(size_t bytes, void* user),
    void (*free_fn)(void* block, void* user),
    void* user);

/** What this chrome has needed: widget slots ever handed out (the high
 *  water; slots recycle), the most prims one build held, and the capacities
 *  it was given. For sizing RevConfig [memory] chrome_widgets / chrome_prims. */
void
ToriRSChrome_Usage(
    struct ToriRSChrome const* ui,
    int* out_widgets,
    int* out_widget_capacity,
    int* out_prims,
    int* out_prim_capacity);

/** At most `widgets` widget slots and `prims` display-list entries (0 =
 *  the TORIRS_CHROME_MAX_* default). Before the first of either is made; a
 *  chrome that needs more overflows (`overflow`) as at the default cap. */
void
ToriRSChrome_SetCapacity(
    struct ToriRSChrome* ui,
    int widgets,
    int prims);

/**
 * Executor-only acknowledgement of every queued retained mutation.
 *
 * A successful delta drain or authoritative snapshot calls this once. It
 * clears both the journal and its O(1) coalescing indexes; model callers must
 * not use it to discard changes that a bound executor has not consumed.
 */
void
ToriRSChrome_ChangeJournalAcknowledge(struct ToriRSChrome* ui);

/**
 * Set the device pixels per chrome pixel to the integer `scale`,
 * TORIRS_CHROME_SCALE_MIN..TORIRS_CHROME_SCALE_MAX: exactly
 * ToriRSChrome_SetScaleQ(ui, 4 * scale).
 */
void
ToriRSChrome_SetScale(struct ToriRSChrome* ui, int scale);

/**
 * Set the device pixels per chrome pixel to q / 4, q in
 * TORIRS_CHROME_SCALE_Q_MIN..TORIRS_CHROME_SCALE_Q_MAX (5 = 1.25x, 6 = 1.5x,
 * 7 = 1.75x, 10 = 2.5x; the multiples of 4 are the integer scales).
 *
 * A relayout, not a transform: every panel is remeasured against the faces at
 * that scale, so rows grow with the text in them instead of text overflowing
 * boxes sized for a smaller face. Panel ORIGINS are left alone -- whoever
 * placed a panel knows whether it meant a device pixel or a chrome one, and
 * this module does not.
 *
 * The model itself allocates nothing here: the glyph atlases and the scaled
 * skin a fractional scale draws from are the DRAWER's, built by
 * ToriRSChromeBake_SetScaleQ (torirs_chrome_bake.h), which calls this. A host
 * that draws through the scene bridge (UITreeSceneBridge_EnsureDebugFont,
 * after UITreeSceneBridge_SetChromeScaleQ) must map the font slots onto the
 * same scale's faces, or the layout and the glyphs disagree.
 */
void
ToriRSChrome_SetScaleQ(struct ToriRSChrome* ui, int q);

/**
 * Tell a DOM presentation (TORIRS_CHROME_CMD_SCALE) the scale to zoom its 1x
 * page by: `q` quarters of a device pixel per chrome pixel (the scale asked
 * for, the one this model lays out at and the native draw path draws; the
 * DOM reaches it by CSS zoom), on a page whose
 * browser already draws `density_percent` / 100 device pixels per CSS pixel.
 *
 * The density is the presentation's own: the DOM authors in CSS pixels, and a
 * HighDPI page's CSS pixel is already devicePixelRatio device pixels, so
 * zooming it by q / 4 as well would count the display twice (a 2x display
 * would draw the page at 4x). The executor is told q / (4 * density), which
 * is 1 -- no zoom -- at Auto on any display.
 *
 * q in TORIRS_CHROME_SCALE_Q_MIN..MAX, density_percent > 0. Not called: the
 * page is zoomed by the layout scale, scale_q / 4, as before.
 */
void
ToriRSChrome_SetPageScale(struct ToriRSChrome* ui, int q, int density_percent);

/**
 * Text rendering, a device-local setting (the editor's View menu, beside the
 * chrome scale): 0 = bitmap at whole scales, 1 = smooth always (the vector
 * face at 1x, 2x and 3x too). Measurement is unchanged -- the vector face's
 * advances are the bitmap's -- so nothing reflows. A drawer that rasterises
 * the bake reads it per text prim (ToriRSChromeBake_SetTextSmooth builds the
 * atlases first); a DOM presentation hears it as SCALE's `h`
 * (TORIRS_CHROME_CMD_SCALE) and swaps to the vector web fonts.
 */
void
ToriRSChrome_SetTextSmooth(struct ToriRSChrome* ui, int smooth);

/** The text-rendering mode SetTextSmooth last set: 0 or 1. */
int
ToriRSChrome_TextSmooth(struct ToriRSChrome const* ui);

/** The integer TIER (see `scale`): the scale itself at q = 4, 8, 12. */
int
ToriRSChrome_Scale(struct ToriRSChrome const* ui);

/** The scale in quarter units. */
int
ToriRSChrome_ScaleQ(struct ToriRSChrome const* ui);

/** `px` chrome pixels in this chrome's device pixels:
 *  ToriRSChrome_ScalePx(ui->scale_q, px). The converter the editor's own
 *  layout uses, so its metrics land on the chrome's grid. */
int
ToriRSChrome_Px(struct ToriRSChrome const* ui, int px);

/**
 * The surface this chrome is drawn onto, so a POPUP can stay inside it.
 *
 * Panels are placed by their owner, who clamps them into the canvas itself.
 * An open dropdown list is not a panel and is not placed by anybody: it hangs
 * off the row that opened it and is deliberately allowed to escape that row's
 * panel -- a 320-wide settings window would otherwise have to hold a list it
 * has no room for. What it may NOT escape is the canvas, because the pointer
 * cannot go there: a list opened by the last row of a full-height window drew
 * one entry against the bottom edge and put the other eight off-screen, which
 * is a control that cannot be used at all.
 *
 * So the owner states the box, in the same chrome pixels the panels are placed
 * in, and the popups fold up into it. Zero (the Init default) means unstated,
 * and nothing is clamped -- a caller that never says how big its surface is
 * gets the behaviour it had before it could.
 */
void
ToriRSChrome_SetSurface(struct ToriRSChrome* ui, int width, int height);

/**
 * Choose which of the interfaces' two booleans every checkbox wears.
 *
 * A relayout, like SetScale and for the same reason: the two arts are
 * different sizes, so the row a checkbox sits in is a different width
 * afterwards. Every panel is dirtied and the whole chrome damaged.
 *
 * @param style enum ToriRSChromeCheckStyle. An unknown value is kept as it
 *        arrived and drawn as TICK -- see ToriRSChrome_CheckSlot for why the
 *        drawers are lenient about a style they have not heard of.
 */
void
ToriRSChrome_SetCheckStyle(struct ToriRSChrome* ui, int style);

/** enum ToriRSChromeCheckStyle, as SetCheckStyle left it. */
int
ToriRSChrome_CheckStyle(struct ToriRSChrome const* ui);

/** Edge of the box a checkbox reserves for its art, at 1x -- the size of the
 *  sprite this style wears. @see TORIRS_CHROME_M_BOX_SQUARE. */
int
ToriRSChrome_CheckBoxMetric(int style);

/** Drop every panel and widget. The theme survives; the vacated area is damaged. */
void
ToriRSChrome_Reset(struct ToriRSChrome* ui);

void
ToriRSChrome_SetTheme(struct ToriRSChrome* ui, struct ToriRSChromeTheme const* theme);

/**
 * Does `theme` name any UI face (TORIRS_CHROME_FONT_UI and up) for a role, or
 * the icon face? What a host asks before it registers those faces with its
 * drawer: the two older themes answer 0, and a session that wears only them
 * never builds a UI atlas.
 */
int
ToriRSChrome_ThemeUsesUiFonts(struct ToriRSChromeTheme const* theme);

/* ---- building ----------------------------------------------------------- */

/**
 * Add a panel. @param fixed_w 0 sizes it to its widest row.
 * @return panel handle, or -1 when full.
 */
int
ToriRSChrome_PanelAdd(
    struct ToriRSChrome* ui,
    int style,
    int x,
    int y,
    int fixed_w,
    char const* title);

void
ToriRSChrome_PanelMove(struct ToriRSChrome* ui, int panel, int x, int y);

void
ToriRSChrome_PanelSetVisible(struct ToriRSChrome* ui, int panel, int visible);

/**
 * Give a window panel a resize grip in its bottom-right corner.
 *
 * Window panels only -- a menu panel is a popup sized to its rows, with
 * nothing a hand-set size would mean. @see ToriRSChromePanel::resizable for what
 * happens to rows a shrunk panel no longer has room for.
 */
void
ToriRSChrome_PanelSetResizable(struct ToriRSChrome* ui, int panel, int resizable);

/** A hollow panel: frame and title bar only, the body drawn by and handed
 *  through to whatever is under it. @see ToriRSChromePanel::hollow */
void
ToriRSChrome_PanelSetHollow(struct ToriRSChrome* ui, int panel, int hollow);

/** Collapse `panel` to its title bar, or expand it. @see ToriRSChromePanel::collapsed. */
void
ToriRSChrome_PanelSetCollapsed(struct ToriRSChrome* ui, int panel, int collapsed);
int
ToriRSChrome_PanelIsCollapsed(struct ToriRSChrome const* ui, int panel);
/** The height a WINDOW panel has when collapsed (its header block and the
 *  bottom border), in chrome pixels at the current scale -- what a column
 *  layout reserves for a collapsed member before any Build. */
int
ToriRSChrome_PanelCollapsedHeight(struct ToriRSChrome const* ui, int panel);

/**
 * The panel's body: its box minus the title bar (with the rule under it), the
 * border rails or frame, and the bottom rule -- the part a hollow panel hands
 * through. Computed from the panel's LIVE position and size (its fixed size
 * when set, else the last Build's), so it is right the moment a host has
 * moved or sized the panel, before the next Build.
 */
struct ToriRSChromeRect
ToriRSChrome_PanelBodyRect(struct ToriRSChrome const* ui, int panel);

/**
 * Give a panel the interfaces' nine-slice border.
 *
 * @see ToriRSChromePanel::framed for what it replaces and why it is asked for
 * rather than implied by the panel's style. A build with no frame in its baked
 * skin keeps the rails, layout included.
 */
void
ToriRSChrome_PanelSetFramed(struct ToriRSChrome* ui, int panel, int framed);

/**
 * Give a panel a Close button in its title bar: the interfaces' own window X.
 *
 * Closing DISCARDS, which is what closing has always meant here -- staged rows
 * live in the chrome and nothing writes them but their own Save. There is no
 * commit-on-the-way-out beside it: a page that stages edits carries Save and
 * Revert as labelled rows, and a second, unlabelled copy of Save in the title
 * bar is a control a user has to already know about to use.
 */
void
ToriRSChrome_PanelSetClosable(struct ToriRSChrome* ui, int panel, int closable);

/**
 * Give a panel a Pop out button in its title bar, left of its Close: a click
 * latches the panel for ToriRSChrome_TakePopOut and does nothing else (the
 * host decides what popping out is). Opt-in.
 */
void
ToriRSChrome_PanelSetPoppable(struct ToriRSChrome* ui, int panel, int poppable);

/** The panel whose Pop out was clicked since the last call, or -1. */
int
ToriRSChrome_TakePopOut(struct ToriRSChrome* ui);

/** Screen boxes of a panel's title-bar Close and Pop out buttons, as last
 *  drawn (zero rects when it has none or was never built): what a test or a
 *  driver presses. */
struct ToriRSChromeRect
ToriRSChrome_PanelCloseRect(struct ToriRSChrome const* ui, int panel);

struct ToriRSChromeRect
ToriRSChrome_PanelPopOutRect(struct ToriRSChrome const* ui, int panel);

/**
 * Give a panel a Dock button in its title bar, left of its Pop out (else of
 * its Close, else at the right end), in the baked DockButton art: a click
 * latches the panel for ToriRSChrome_TakeDock and does nothing else (the host
 * decides what docking is). Opt-in. Title-bar furniture, like Close and Pop
 * out, so it crosses no executor seam: the DOM executor draws no panel title
 * bar of its own.
 */
void
ToriRSChrome_PanelSetDockable(struct ToriRSChrome* ui, int panel, int dockable);

/** The panel whose Dock was clicked since the last call, or -1. */
int
ToriRSChrome_TakeDock(struct ToriRSChrome* ui);

/** Screen box of a panel's title-bar Dock button, as last drawn (a zero rect
 *  when it has none). */
struct ToriRSChromeRect
ToriRSChrome_PanelDockRect(struct ToriRSChrome const* ui, int panel);

/** The edges a press at (x, y) would resize (TORIRS_CHROME_EDGE_* bits) and
 *  which panel, or 0: the border band of a visible, resizable, floating
 *  WINDOW, topmost first. The grip's corner is RIGHT|BOTTOM. */
int
ToriRSChrome_PanelEdgeAt(struct ToriRSChrome const* ui, int x, int y, int* out_panel);

/**
 * Set a panel's hand-picked width, or 0 to go back to sizing from content.
 *
 * The counterpart to the `fixed_w` PanelAdd takes: a width authored in chrome
 * pixels stops being right the moment the scale changes, and a panel that
 * cannot be re-widened keeps a 1x column around a 2x row -- which draws as
 * text cut off mid-word, the exact symptom of a UI that was scaled halfway.
 */
void
ToriRSChrome_PanelSetFixedWidth(struct ToriRSChrome* ui, int panel, int width);

/** Height counterpart to PanelSetFixedWidth; 0 returns to content sizing. */
void
ToriRSChrome_PanelSetFixedHeight(struct ToriRSChrome* ui, int panel, int height);

/** Resolved bounds of a panel as of the last Build. 0 when unknown. */
struct ToriRSChromeRect
ToriRSChrome_PanelRect(struct ToriRSChrome const* ui, int panel);

/* ---- attachment (compound windows) ---------------------------------------- */

/**
 * Attach `panel` under `parent`, or detach it (`parent` -1): from the next
 * Build the panel's box is derived from the parent's (ToriRSChromePanel::
 * attach_to). Both must be WINDOW panels; a parent may not itself be
 * attached (no chains), and a panel may not be attached to itself. Several
 * panels may be attached to one parent -- the VISIBLE one is the compound's
 * child (the map editor shows one member of a group at a time).
 */
void
ToriRSChrome_PanelAttach(struct ToriRSChrome* ui, int panel, int parent);
/** The panel `panel` is attached under, or -1. */
int
ToriRSChrome_PanelAttachedTo(struct ToriRSChrome const* ui, int panel);
/** The visible panel attached under `panel`, or -1. */
int
ToriRSChrome_PanelAttachedChild(struct ToriRSChrome const* ui, int panel);
/**
 * The outline of the compound `panel` belongs to, as of the last Build: its
 * own box joined with its parent's (attached) or its visible child's. A
 * panel attached to nothing with nothing attached is just its own rect.
 */
struct ToriRSChromeRect
ToriRSChrome_PanelExtent(struct ToriRSChrome const* ui, int panel);

/**
 * Put `panel` on a layer: TORIRS_CHROME_LAYER_BASE (docked windows and every
 * panel that never asked), _FLOAT (a floating window) or _TOP (a bar that is
 * always over the windows, or a popup panel that opens over them).
 * Compare-then-set.
 *
 * The layer orders the DRAWING and every HIT TEST together: a panel on a
 * higher layer is drawn over a lower one wherever the two were created, and
 * a press, a wheel, a hover or a title-bar button on it never reaches the
 * panel underneath. Inside a layer the last raised wins
 * (ToriRSChrome_PanelRaise). Moving a panel onto _FLOAT or _TOP raises it
 * there; moving it back to _BASE forgets its raise, so BASE panels keep the
 * array's order among themselves.
 *
 * A compound is one window: state the layer on its ROOT (the panel the others
 * are attached under). An attached panel's own layer is not read until it is
 * detached, so a window that moves between a docked group and a floating one
 * needs no bookkeeping beyond the two roots' layers.
 */
void
ToriRSChrome_PanelSetLayer(struct ToriRSChrome* ui, int panel, int layer);

/** The layer `panel` is drawn and hit on: its compound root's. */
int
ToriRSChrome_PanelLayer(struct ToriRSChrome const* ui, int panel);

/**
 * Bring `panel` (the whole compound it belongs to) to the top of its layer.
 *
 * The chrome does this itself for a _FLOAT panel when it is shown and when
 * it is pressed, and for a _TOP panel when it is shown; a host calls it for
 * a window it wants in front without either (View > Hotkeys on a panel that
 * is already open). A _BASE panel never raises -- the call does nothing
 * there -- and no raise crosses a layer.
 */
void
ToriRSChrome_PanelRaise(struct ToriRSChrome* ui, int panel);

/* Modifier bits for ToriRSChrome_SetModifiers (the editor's EDITOR_HK_MOD_*
 * values, so a host passes its own mask through). */
#define TORIRS_CHROME_MOD_CTRL 1u
#define TORIRS_CHROME_MOD_SHIFT 2u
#define TORIRS_CHROME_MOD_ALT 4u
/**
 * The modifier keys held now, for the presses that follow (ToriRSChrome::
 * mods). A host calls it before routing each frame's pointer; one that never
 * does gets the plain behaviour everywhere.
 */
void
ToriRSChrome_SetModifiers(struct ToriRSChrome* ui, unsigned mods);

/** @return widget handle, or -1 when full / panel invalid. */
int
ToriRSChrome_Label(struct ToriRSChrome* ui, int panel, char const* text);

/** As ToriRSChrome_Label with an explicit colour (0 = theme). */
int
ToriRSChrome_LabelColored(struct ToriRSChrome* ui, int panel, char const* text, uint32_t color);

/**
 * Mark a LABEL of a MENUBAR strip as a group's CAPTION: the word that names
 * the run of items after it ("Level", "Workspace"), not an item.
 *
 * Under a `flat_controls` theme a caption is drawn in `font_small` and
 * `text_dim`, after a rule that separates its group from the one before; any
 * spaces it starts with are the room the rule stands in and are not drawn.
 * Under the two older themes, and in any other panel style, it draws as the
 * label it is. Model state only: no command carries it, and a DOM
 * presentation shows the label unchanged. `widget` must be a live LABEL.
 */
void
ToriRSChrome_LabelSetCaption(struct ToriRSChrome* ui, int widget, int caption);

/** Read-only semantic panel components, retained as distinct DOM elements. */
int
ToriRSChrome_Heading(struct ToriRSChrome* ui, int panel, char const* text);
int
ToriRSChrome_Paragraph(struct ToriRSChrome* ui, int panel, char const* text);
int
ToriRSChrome_KeyValue(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* value);
int
ToriRSChrome_Progress(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* detail,
    int percent);
int
ToriRSChrome_Error(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* detail);
void
ToriRSChrome_SetProgress(struct ToriRSChrome* ui, int widget, int percent);

int
ToriRSChrome_Checkbox(struct ToriRSChrome* ui, int panel, char const* label, int checked);

/**
 * A roster row: `label`, a switch showing `checked`, and -- when `has_action`
 * -- a settings affordance that reports through
 * ToriRSChrome_ActivationWasAction instead of flipping the switch.
 *
 * @see TORIRS_CHROME_W_LISTROW for why this is not a checkbox.
 */
int
ToriRSChrome_ListRow(
    struct ToriRSChrome* ui, int panel, char const* label, int checked, int has_action);

/**
 * A roster row for something that cannot be switched off: `label` and the
 * settings affordance, and no switch.
 *
 * Not `ListRow(..., checked = 1, ...)` with the toggle ignored, because a
 * switch drawn on is a switch that says it can be turned off -- clicking it
 * would be the one control on the page that does nothing, which reads as a
 * broken row rather than as a fixed one. The column is not merely disabled,
 * it is not there, and the name takes the space.
 */
int
ToriRSChrome_ListRowLocked(struct ToriRSChrome* ui, int panel, char const* label);

/**
 * A full-width navigation row: primary `label`, optional secondary `summary`,
 * no settings well, and no switch. Activating it reports through
 * ToriRSChrome_ActivationWasAction.
 */
int
ToriRSChrome_ActionRow(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* summary);

int
ToriRSChrome_TextInput(struct ToriRSChrome* ui, int panel, char const* label, char const* text);

/**
 * A multiline field: `label` on its own line, then a box `rows` lines tall.
 *
 * `rows` <= 0 asks for TORIRS_CHROME_M_TEXTAREA_ROWS; anything past
 * TORIRS_CHROME_M_TEXTAREA_ROWS_MAX is clamped to it, because the number comes
 * from a plugin manifest and a box taller than the panel is a page with no way
 * to reach the rows under it.
 *
 * @see TORIRS_CHROME_W_TEXTAREA for why this is a kind of its own.
 */
int
ToriRSChrome_TextArea(
    struct ToriRSChrome* ui, int panel, char const* label, char const* text, int rows);

/**
 * Add a bounded custom drawing well. `height` is in current chrome pixels;
 * non-positive asks for TORIRS_CHROME_M_CUSTOM_H at the instance scale.
 */
int
ToriRSChrome_Custom(struct ToriRSChrome* ui, int panel, char const* label, int height);

/**
 * Resize an existing custom well in place.
 *
 * A well's height is a VALUE of a widget that already exists, not a change of
 * page: a list that grows a row restates its height and everything below it
 * relayouts, with every widget, DOM control and caret surviving. Declaring
 * the page again to say the same thing tears down the retained tree and the
 * executor's mounted page with it, which is what a growing list showed as a
 * flash. Same clamps as ToriRSChrome_Custom; a height it already has is free.
 */
void
ToriRSChrome_SetCustomHeight(struct ToriRSChrome* ui, int widget, int height);

/**
 * Resolve a custom well after Build.
 *
 * `out_region` is the complete inner drawing rectangle. `out_clip` is its
 * visible intersection with the panel's scroll/content clip. Returns zero for
 * a non-custom, hidden, or wholly clipped row and clears both outputs.
 */
int
ToriRSChrome_CustomRegion(
    struct ToriRSChrome const* ui,
    int widget,
    struct ToriRSChromeRect* out_region,
    struct ToriRSChromeRect* out_clip);

/** Queue one bounds-checked custom activation in logical coordinates. */
int
ToriRSChrome_CustomActivate(
    struct ToriRSChrome* ui, int widget, int local_x, int local_y);

/**
 * The same, for a SECONDARY click.
 *
 * A CUSTOM well is ONE control, so everything inside it is arithmetic on the
 * coordinates -- and until this existed a well could be told where it was
 * clicked but never that the click was the other button, so a plugin whose
 * strip has per-band and per-cell operations had nowhere to put them and left
 * them as buttons under a selected row.
 */
int
ToriRSChrome_CustomMenu(
    struct ToriRSChrome* ui, int widget, int local_x, int local_y);

/**
 * A secondary click at a point, hit-tested like a release.
 *
 * Separate from ToriRSChrome_MouseUp because a secondary click has no press
 * half here: the routing feeds only the LEFT button's press/release into this
 * library, so there is no `press` for a right button to be matched against and
 * requiring one would make the channel dead. Returns 1 when a well took it.
 *
 * With a dropdown list or a menu open it dismisses the list instead, the way
 * the primary press does (ToriRSChrome_MouseDown), and returns 1: outside the
 * list it closes it and the chrome owns the pointer for that frame, inside it
 * does nothing.
 */
int
ToriRSChrome_SecondaryClick(struct ToriRSChrome* ui, int x, int y);

/** Mark one widget dirty without changing its semantic value. */
void
ToriRSChrome_WidgetInvalidate(struct ToriRSChrome* ui, int widget);

/** Bind a copied external identity before presentation. Changing it forces a
 * remove/add transaction so listeners holding the prior identity go stale. */
void ToriRSChrome_WidgetSetIntentSerial(
    struct ToriRSChrome* ui, int widget, uint32_t serial);

/**
 * Break `text` into display lines that fit `width` pixels, at `font_slot`.
 *
 * Writes each line's byte OFFSET into `out_start` and its length into
 * `out_len` (both optional), and returns how many lines there are -- at least
 * one, even for an empty string, because an empty box still has a caret on a
 * first line. A line ends at a '\n' (which is not part of it) or where the
 * next word would not fit; a single word longer than the box is broken mid-word
 * rather than run off the edge.
 *
 * Public because more than one presentation wraps the same string for the same
 * box and they all have to break it in the same places. It measures with
 * the baked advance tables, which are a pure function of the slot -- no chrome
 * instance, no cache, nothing to be uninitialised.
 */
int
ToriRSChrome_WrapText(
    int font_slot,
    int scale,
    char const* text,
    int width,
    int* out_start,
    int* out_len,
    int max_lines);

/** ToriRSChrome_WrapText at scale `q` (quarter units); WrapText is this at
 *  4 * scale. */
int
ToriRSChrome_WrapTextQ(
    int font_slot,
    int q,
    char const* text,
    int width,
    int* out_start,
    int* out_len,
    int max_lines);

/**
 * A dropdown over `options`, which is BORROWED and must outlive the widget.
 *
 * `option_count` is clamped to TORIRS_CHROME_OPTION_MAX and then to the space
 * remaining in TORIRS_CHROME_LEGACY_OPTIONS_TOTAL_MAX; the retained widget
 * borrows only that prefix (possibly empty when the page budget is full).
 *
 * @param selected index into the retained prefix, or -1 for none.
 * @return widget handle, or -1 when full / panel invalid.
 */
int
ToriRSChrome_Dropdown(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    char const* const* options,
    int option_count,
    int selected);

/** Point a dropdown at a list. `option_count` is clamped first to
 *  TORIRS_CHROME_OPTION_MAX and then to the remaining page-wide legacy-option
 *  budget; only that borrowed prefix is retained. Replacing a list credits its
 *  old count before applying the clamp. Clamps the selection and closes the
 *  list if its bounded text changed. Contents are hashed, so refilling the same
 *  borrowed pointer array/buffers is detected; equal text/count/selection is a
 *  retained no-op even when the borrow moves to another array. */
void
ToriRSChrome_DropdownSetOptions(
    struct ToriRSChrome* ui,
    int widget,
    char const* const* options,
    int option_count,
    int selected);

/**
 * Lossless V2 dropdown. Values, labels, enabled state, and detail are copied;
 * duplicate or delimiter-containing labels have no identity role.
 * `selected_value` may name a disabled row so an unavailable saved choice can
 * remain visible, but user input cannot select a disabled row.
 */
int
ToriRSChrome_DropdownStructured(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    struct ToriRSChromeSelectOptionInput const* options,
    int option_count,
    char const* selected_value);

void
ToriRSChrome_DropdownSetStructuredOptions(
    struct ToriRSChrome* ui,
    int widget,
    struct ToriRSChromeSelectOptionInput const* options,
    int option_count,
    char const* selected_value);

/** Selected index, or -1. */
int
ToriRSChrome_DropdownSelected(struct ToriRSChrome const* ui, int widget);

/** Stable value for a structured dropdown; legacy dropdowns return its label. */
char const*
ToriRSChrome_DropdownSelectedValue(struct ToriRSChrome const* ui, int widget);

/** False only for an out-of-range or disabled structured row. */
int
ToriRSChrome_DropdownOptionEnabled(
    struct ToriRSChrome const* ui, int widget, int option);

/** Stable value for one structured row, or the legacy label. */
char const*
ToriRSChrome_DropdownOptionValue(
    struct ToriRSChrome const* ui, int widget, int option);

void
ToriRSChrome_DropdownSetSelected(struct ToriRSChrome* ui, int widget, int selected);

/* ---- HSL16 colour ------------------------------------------------------
 *
 * The unit a model face is actually coloured in: 6-bit hue, 3-bit saturation,
 * 7-bit lightness, packed `(h << 10) | (s << 7) | l`. Everything a plugin
 * hands the engine as a colour ends up here, so a picker that works in this
 * space is a picker whose every value survives the trip.
 *
 * Computed rather than pulled from the rasteriser's g_hsl16_to_pixel_table, and
 * that is the module's no-dependency rule (see the header note) rather than a
 * preference: ui/ links no renderer, so the chrome would draw grey swatches in
 * every test and in any build whose palette had not been initialised yet. It
 * is a PORT of pix3d_init_palette at brightness 0.8 -- the same arithmetic on
 * the same constants -- with the one pow() replaced by a baked 256-entry gamma
 * ramp. That the two agree for all 32768 entries is asserted by
 * test-debug-overlay-visual, which links both; if the client ever changes its
 * palette brightness, that test is what says so.
 */

/** Packed HSL16 -> 0xRRGGBB. Out-of-range input is masked, never rejected:
 *  the low 16 bits are the whole domain. */
uint32_t
ToriRSChrome_Hsl16ToRgb(int hsl16);

/**
 * 0xRRGGBB -> a packed HSL16, quantised exactly as the reference's rgbToHSL
 * does -- ceilings, `% 63` and all.
 *
 * This is what the game's own toolchain used to turn authored art into palette
 * indices, so it is what makes a chosen colour land on the entry the cache's
 * models already use, and it is what the plugin api exposes as `hsl_from_rgb`.
 *
 * It is NOT an inverse of ToRgb and cannot be made into one: the palette puts
 * hue h at (h + 0.5) / 64 and this recovers it with `ceil(hue * 64) % 63`, so
 * a round trip moves the hue by one and the saturation by more. Use
 * ToriRSChrome_Hsl16NearestRgb wherever the round trip has to hold still.
 */
int
ToriRSChrome_Hsl16FromRgb(uint32_t rgb);

/**
 * 0xRRGGBB -> the palette entry that is actually CLOSEST to it.
 *
 * The conversion a picker needs, and a different question from the one above.
 * A colour row's value is a palette entry and the config store holds its hex,
 * so every open reads a colour back through this -- and with the reference
 * quantiser that read moved the colour, by one hue step and two saturation
 * steps, EVERY TIME. Sixty-three thousand of the sixty-five thousand entries
 * failed to survive one round trip, so a saved marker colour drifted a shade
 * per session and nothing anywhere said why.
 *
 * Exact, by search: an entry whose RGB matches is at distance zero, so
 * `Nearest(ToRgb(h))` always yields an entry with ToRgb(h)'s exact colour and
 * the round trip is stable by construction. The search is the full 32768-entry
 * palette in the sum-of-squares sense; it costs about a millisecond, and it
 * runs when a panel is BUILT rather than when it is drawn.
 */
int
ToriRSChrome_Hsl16NearestRgb(uint32_t rgb);

/** Split a packed HSL16 into its three axes. Any of the outs may be NULL. */
void
ToriRSChrome_Hsl16Split(int hsl16, int* hue, int* sat, int* lum);

/** Repack three axes, each clamped to its own field width. */
int
ToriRSChrome_Hsl16Pack(int hue, int sat, int lum);

/**
 * "#RRGGBB" (or "RRGGBB", or "0xRRGGBB") -> 0xRRGGBB.
 * @return 0 when `text` is not a colour, leaving `*out` alone.
 *
 * Tolerant of the spellings a config file and a wiki page actually carry,
 * strict about the digit count: a half-typed "#00FF" is a value the user is
 * still in the middle of, and guessing at it would snap the swatch to a colour
 * they never asked for while they are still typing.
 */
int
ToriRSChrome_ParseHexRgb(char const* text, uint32_t* out);

/** Which bar of the open picker popup a gesture is on. */
enum ToriRSChromeColorBar
{
    TORIRS_CHROME_COLORBAR_NONE = -1,
    TORIRS_CHROME_COLORBAR_HUE = 0,
    TORIRS_CHROME_COLORBAR_SAT,
    TORIRS_CHROME_COLORBAR_LUM,
    TORIRS_CHROME_COLORBAR_COUNT
};

/** How many distinct values each bar spans -- the field widths of HSL16. */
#define TORIRS_CHROME_COLOR_HUE_STEPS 64
#define TORIRS_CHROME_COLOR_SAT_STEPS 8
#define TORIRS_CHROME_COLOR_LUM_STEPS 128

/**
 * An HSL16 colour row: `label`, a swatch, an editable hex, and a popup of the
 * three axes behind the swatch.
 *
 * @param hsl16 the initial value; see ToriRSChrome_Hsl16FromRgb to come from
 *        an RGB. @return widget handle, or -1 when full / panel invalid.
 */
int
ToriRSChrome_ColorPick(struct ToriRSChrome* ui, int panel, char const* label, int hsl16);

/** The packed HSL16 a picker is showing, or -1 when `widget` is not one. */
int
ToriRSChrome_ColorPickValue(struct ToriRSChrome const* ui, int widget);

/** Set a picker's value and re-derive the hex it shows. Masks to 16 bits. */
void
ToriRSChrome_ColorPickSet(struct ToriRSChrome* ui, int widget, int hsl16);

/**
 * Take the hex currently in the field as the value, quantising it.
 *
 * Called when an edit is committed rather than on every keystroke: half a hex
 * is not a colour, and a swatch that jumped through six wrong colours while
 * the user typed the right one would read as a fault. @return 1 when the text
 * parsed and the value moved.
 */
int
ToriRSChrome_ColorPickCommitText(struct ToriRSChrome* ui, int widget);

/** Is the picker's bar popup open? */
int
ToriRSChrome_ColorPickIsOpen(struct ToriRSChrome const* ui, int widget);

/** Open or close it. Opening closes any other popup, including a dropdown's
 *  list -- only one thing floats over the chrome at a time. */
void
ToriRSChrome_ColorPickSetOpen(struct ToriRSChrome* ui, int widget, int open);

int
ToriRSChrome_Separator(struct ToriRSChrome* ui, int panel);

int
ToriRSChrome_MenuItem(struct ToriRSChrome* ui, int panel, char const* text);

/**
 * A menu title for a MENUBAR panel: a dropdown in menu mode.
 *
 * Activation fires when a row of the opened list is chosen;
 * ToriRSChrome_DropdownSelected then says which row, and the caller runs the
 * command it maps to. The selection is not a value -- it is cleared on every
 * open -- which is the difference between a menu and a picker.
 *
 * The opened list shows its rows: it is as tall as all of them where the
 * surface (ToriRSChrome_SetSurface) has the room, and only a list taller
 * than the surface less a margin scrolls (2026-11-09; it used to stop at
 * TORIRS_CHROME_DROPDOWN_ROWS like a value list, so a fifty-row menu was ten
 * rows behind a scrollbar). With no surface stated it keeps that ceiling.
 */
int
ToriRSChrome_MenuDrop(
    struct ToriRSChrome* ui,
    int panel,
    char const* title,
    char const* const* options,
    int option_count);

/** A pressable box captioned `text`. @see TORIRS_CHROME_W_BUTTON. */
int
ToriRSChrome_Button(struct ToriRSChrome* ui, int panel, char const* text);

/**
 * The chord a BUTTON wears: a keycap right-aligned inside the plate, in the
 * Small face, with the caption centred in what is left of the plate and
 * elided when it does not fit there. The row stays one grid row tall.
 *
 * `chord` is the hotkey table's display spelling, copied (23 bytes); "" clears
 * it. `widget` must be a live BUTTON. Compare-then-set, journalled as
 * TORIRS_CHROME_CMD_WIDGET_CHORD.
 */
void
ToriRSChrome_ButtonSetChord(struct ToriRSChrome* ui, int widget, char const* chord);

/**
 * `fill` 1: the BUTTON's plate is as wide as its row instead of the label
 * column, for a panel whose buttons are a column of commands: the caption and
 * its keycap then have the panel's width to share, and widening the panel
 * widens them. `widget` must be a live BUTTON.
 */
void
ToriRSChrome_ButtonSetFill(struct ToriRSChrome* ui, int widget, int fill);

/**
 * A tab strip over `titles`, which is BORROWED and must outlive the widget.
 *
 * One per panel. Selecting a tab shows the widgets stamped with its index and
 * hides the rest; @see ToriRSChrome_PanelBeginTab for how rows get stamped.
 * Activation fires on every change, so a caller can react to the switch.
 * Titles use the same per-widget and page-wide legacy-option clamps as a
 * dropdown.
 *
 * @return widget handle, or -1 when full / panel invalid.
 */
int
ToriRSChrome_Tabs(
    struct ToriRSChrome* ui,
    int panel,
    char const* const* titles,
    int title_count,
    int selected);

/** Point a tab strip at a different list of titles, clamping the selection.
 *  Widgets stamped past the new end become unreachable, so a caller that
 *  shortens a strip normally clears the panel and rebuilds it. */
void
ToriRSChrome_TabsSetTitles(
    struct ToriRSChrome* ui,
    int widget,
    char const* const* titles,
    int title_count);

/** Which tab of `panel` is showing. 0 for a panel with no strip. */
int
ToriRSChrome_PanelActiveTab(struct ToriRSChrome const* ui, int panel);

void
ToriRSChrome_PanelSetActiveTab(struct ToriRSChrome* ui, int panel, int tab);

/**
 * Stamp every widget added to `panel` from here on with `tab`; -1 for rows that
 * belong to every tab. @see ToriRSChromePanel::build_tab.
 */
void
ToriRSChrome_PanelBeginTab(struct ToriRSChrome* ui, int panel, int tab);

/** Let rows past the bottom scroll into view. @see ToriRSChromePanel::scrollable. */
void
ToriRSChrome_PanelSetScrollable(struct ToriRSChrome* ui, int panel, int scrollable);

/** Retitle a panel. The title is where a paged window says which page is up,
 *  so it changes at runtime rather than only at PanelAdd. */
void
ToriRSChrome_PanelSetTitle(struct ToriRSChrome* ui, int panel, char const* title);

/**
 * Remove one widget, returning its slot to the free list.
 *
 * The handle is dead afterwards and every latch that pointed at it (focus,
 * hover, press, the pending activation, an open dropdown list) is cleared, so a
 * removal can never leave the chrome holding a widget that is no longer there.
 */
void
ToriRSChrome_WidgetRemove(struct ToriRSChrome* ui, int widget);

/**
 * The row before `widget` in its panel's list, or -1 when it is the first.
 *
 * Read BEFORE a removal, so the replacement can be put back where the old
 * row stood. @see ToriRSChrome_WidgetMoveAfter.
 */
int
ToriRSChrome_WidgetPrev(struct ToriRSChrome const* ui, int widget);

/**
 * Relink one row to sit directly after `after` in its panel's list, or at the
 * head when `after` is -1.
 *
 * The row list is the model's order -- it is what the executors emit in and
 * what the in-canvas builder lays out in -- and a widget is always ADDED at
 * the end. So replacing one row in the middle of a page is two steps: build
 * the fresh row, then move it back to where the old one was. Without the
 * second step the rebuilt row appears at the bottom of the page, which is
 * exactly the symptom a full-page rebuild exists to avoid.
 *
 * Both handles must name live widgets of the SAME panel; moving a row across
 * panels is a different operation and is refused.
 */
void
ToriRSChrome_WidgetMoveAfter(struct ToriRSChrome* ui, int widget, int after);

/**
 * Remove every widget of one panel, leaving the panel itself in place.
 *
 * This is what makes a panel rebuildable. The alternative before it existed was
 * ToriRSChrome_Reset, which takes down every OTHER panel too -- so a consumer
 * that shared an instance could only ever append, and a plugin whose settings
 * changed could not have its rows replaced at all.
 */
void
ToriRSChrome_PanelClearWidgets(struct ToriRSChrome* ui, int panel);

/** Show or hide one widget. Hidden widgets take no space, draw nothing and hit
 *  nothing; the handle stays valid throughout. */
void
ToriRSChrome_SetHidden(struct ToriRSChrome* ui, int widget, int hidden);

/** A model-view box of w x h chrome pixels. Draws nothing until the host
 *  hands it a rendered sprite via ToriRSChrome_ModelViewSet. */
int
ToriRSChrome_ModelView(struct ToriRSChrome* ui, int panel, int w, int h);

/** Point a model view at a scene sprite id the host registered (0 = clear).
 *  The widget draws the sprite at its native size from the box's top-left,
 *  clipped to the box. */
void
ToriRSChrome_ModelViewSet(struct ToriRSChrome* ui, int widget, int scene_sprite_id);

/** As ToriRSChrome_ModelViewSet, for a sprite of `sprite_w` x `sprite_h`
 *  drawn CENTRED in the well and clipped to it: a host that renders one fixed
 *  size for every well (so the renderer's sprite atlas reuses its tile) puts
 *  the model at the sprite's middle and it lands at the well's. */
void
ToriRSChrome_ModelViewSetSprite(
    struct ToriRSChrome* ui,
    int widget,
    int scene_sprite_id,
    int sprite_w,
    int sprite_h);

/** Resize a model view by its OUTER box (its border included), in chrome
 *  pixels: a panel whose well fills its body states the box it has left.
 *  Compare-then-set; a changed size relayouts the panel. */
void
ToriRSChrome_ModelViewSetBox(struct ToriRSChrome* ui, int widget, int box_w, int box_h);

/** A model view's outer box (border included) and its inner well, the
 *  pixels the host's sprite fills. 0 for a widget that is not a model view. */
int
ToriRSChrome_ModelViewBox(
    struct ToriRSChrome const* ui,
    int widget,
    int* out_box_w,
    int* out_box_h,
    int* out_well_w,
    int* out_well_h);

/**
 * Does the chrome own the pointer at (x, y)?
 *
 * True over any visible panel, over the open dropdown or colour popup (both
 * extend beyond their panel), for as long as a gesture the chrome started
 * is still in flight, and -- anywhere on the surface -- for the click that
 * dismissed an open dropdown list or menu, from its press to the end of the
 * frame it is released on (ToriRSChrome::dismiss_press).
 *
 * Const and side-effect free, so the CALLER's own gates can ask it. That is
 * the whole point: a host routes this frame's input to the chrome long before
 * it runs the game's interaction pass, and by then "did the chrome take it"
 * cannot be read off a consumed flag -- the shell sets that flag on every
 * frame for its own replay fence. A press, a wheel or a right click over a
 * panel belongs to the chrome even when the chrome does nothing with it:
 * consumed into nothing beats walking the player under the window.
 */
int
ToriRSChrome_WantsPointer(struct ToriRSChrome const* ui, int x, int y);

/** The pointer test above, for the caller that only asks about the wheel. */
int
ToriRSChrome_WantsWheel(struct ToriRSChrome const* ui, int x, int y);

/* ---- mutation (compare-then-set; a no-op change does not dirty) ---------- */

void
ToriRSChrome_SetText(struct ToriRSChrome* ui, int widget, char const* text);

void
ToriRSChrome_SetLabel(struct ToriRSChrome* ui, int widget, char const* label);

void
ToriRSChrome_SetColor(struct ToriRSChrome* ui, int widget, uint32_t color);

/**
 * How far a panel is scrolled, in logical pixels of content past the top.
 *
 * Read and written rather than only written, because the number is the
 * READER'S PLACE and the only thing that knows it is this library. A page
 * rebuild clears the widget list, which takes the scroll back to the top with
 * it -- so anything that legitimately re-declares a page has to carry the
 * place across, and could not before these existed.
 */
int
ToriRSChrome_PanelScroll(struct ToriRSChrome const* ui, int panel);

/**
 * Put it back. The value is NOT clamped here: the content it would be clamped
 * against is the page that has just been thrown away, and the next Build
 * clamps against the page that replaced it, which is the one that matters.
 */
void
ToriRSChrome_PanelSetScroll(struct ToriRSChrome* ui, int panel, int scroll);

/** Scroll a widget's panel by as little as brings its whole row into view, its
 *  top first when it is taller. After a Build. @return 1 when it moved. */
int
ToriRSChrome_PanelShowWidget(struct ToriRSChrome* ui, int widget);

void
ToriRSChrome_SetChecked(struct ToriRSChrome* ui, int widget, int checked);

int
ToriRSChrome_Checked(struct ToriRSChrome const* ui, int widget);

/**
 * Mark a BUTTON present-but-unavailable, or available again.
 *
 * Both halves, together: the caption goes to the dim ink a disabled dropdown
 * row already draws in, and a click on it activates nothing. A caller that
 * only greyed the caption would ship a button that looks dead and still
 * fires. @see ToriRSChromeWidget::disabled.
 */
void
ToriRSChrome_SetDisabled(struct ToriRSChrome* ui, int widget, int disabled);

int
ToriRSChrome_Disabled(struct ToriRSChrome const* ui, int widget);

/** Live text of a TEXTINPUT / LABEL / MENUITEM. Never NULL. */
char const*
ToriRSChrome_Text(struct ToriRSChrome const* ui, int widget);

/** Show/hide the caret of the focused input. App-driven so ui/ owns no clock. */
void
ToriRSChrome_SetCaretVisible(struct ToriRSChrome* ui, int visible);

/* ---- input -------------------------------------------------------------- */

/**
 * Is any panel of this instance on screen?
 *
 * The gate a host routes input on. Asking the chrome rather than tracking it
 * caller-side is what lets a new panel work the day it is added: the four
 * consumers that share the developer instance each had their own visibility
 * flag, the input gate named only two of them, and the panels the gate did not
 * name received no clicks at all -- inert controls, which reads as a broken
 * panel rather than an unrouted one.
 */
int
ToriRSChrome_HasVisiblePanel(struct ToriRSChrome const* ui);

/**
 * @return widget handle under (x,y), or -1. Only hits visible panels, and of
 * panels that overlap only the one drawn on top there: the stacking order is
 * the drawing's (TORIRS_CHROME_LAYER_*, ToriRSChrome_PanelRaise).
 */
int
ToriRSChrome_HitTest(struct ToriRSChrome const* ui, int x, int y);

/** @return 1 when the overlay consumed the event (pointer was over a panel). */
int
ToriRSChrome_MouseMove(struct ToriRSChrome* ui, int x, int y);

/**
 * The primary button went down at (x, y). @return 1 when the chrome took it.
 *
 * With a dropdown list or a menu open, a press outside the list CLOSES it and
 * is spent on that: it reaches no widget and starts no drag, the chrome
 * answers ToriRSChrome_WantsPointer with 1 until the frame of its release is
 * over, and ToriRSChrome_MouseUp consumes the release -- so clicking the view
 * behind a menu to shut it does nothing in the view. The one press let
 * through is on another menu title of the same panel, which switches menus.
 *
 * A press inside a TORIRS_CHROME_LAYER_FLOAT panel raises it
 * (ToriRSChrome_PanelRaise).
 */
int
ToriRSChrome_MouseDown(struct ToriRSChrome* ui, int x, int y);

/** Fires checkbox toggles and menu activations. @see ToriRSChrome_TakeActivated. */
int
ToriRSChrome_MouseUp(struct ToriRSChrome* ui, int x, int y);

/**
 * The wheel turned `delta` notches at (x, y), positive up.
 *
 * Over the open dropdown list it scrolls the list, a row a notch. Otherwise
 * it goes to the widget under the pointer that scrolls or steps by itself --
 * a VLIST or CODE view (three rows a notch), a GRAPH well that uses the wheel
 * (ToriRSChrome_GraphSetWheel: an event for the host), a SLIDER that holds
 * the focus, or a slider or well in a panel with nothing to scroll -- and
 * failing that it scrolls the PANEL: three rows a notch (the row height and
 * gap at the current scale), never more than its view.
 *
 * A CLOSED dropdown does not take the wheel, and neither does a slider that
 * was not picked, nor a well that never asked for the wheel, in a panel that
 * scrolls: a control that changes its value -- or swallows the notch -- under
 * a pointer merely resting on it does so for someone who was scrolling the
 * page.
 *
 * @return 1 when the chrome consumed it (the pointer was over a list or a
 * panel), so the caller can leave the camera zoom alone.
 */
int
ToriRSChrome_MouseWheel(struct ToriRSChrome* ui, int x, int y, int delta);

/**
 * A pinch with its centre at surface (x, y), `scale` since the last (> 1 is
 * fingers apart). Only a GRAPH well takes one (TORIRS_CHROME_EVENT_GRAPH_PINCH)
 * -- a list or a slider has nothing to scale -- and an open modal swallows it.
 * @return 1 when taken; 0 leaves it to the caller (which drops it: the game
 * has no pinch of its own on a desktop).
 */
int
ToriRSChrome_Pinch(struct ToriRSChrome* ui, int x, int y, double scale);

/**
 * A trackpad's exact scroll at surface (x, y): `dx`, `dy` surface pixels in
 * the platform's convention (+dy scroll up, +dx scroll right).
 *
 * A GRAPH well that takes the wheel (ToriRSChrome_GraphSetWheel, or one in a
 * panel with nothing to scroll) takes it whole
 * (TORIRS_CHROME_EVENT_GRAPH_SCROLL). Over the rows of a panel that scrolls
 * -- any other well among them -- the panel moves by exactly `dy` pixels -- the
 * content follows the fingers, a part pixel kept for the next event -- which
 * is the path that stays pixel-exact whatever a wheel notch is worth; `dx`
 * moves nothing there. Anywhere else (a list, a code view, a held slider, a
 * panel with nothing to scroll, an open popup, off the chrome) returns 0 and
 * the caller routes the integer wheel as it always has.
 */
int
ToriRSChrome_Scroll(struct ToriRSChrome* ui, int x, int y, double dx, double dy);

/** ctrl+wheel zooms a GRAPH well by this a notch, continuously (a fraction
 *  of a notch is the same fraction of the ratio). */
#define TORIRS_CHROME_PINCH_WHEEL_STEP 1.25

/** One frame's wheel-shaped input, for ToriRSChrome_WheelFrame. */
struct ToriRSChromeWheelFrame
{
    /** The pointer, surface pixels. */
    int x;
    int y;
    /** The integer wheel, notches, positive up (LibToriRS_Input mouse_wheel_y). */
    int wheel;
    /** The exact scroll (LibToriRS_Input scroll_*), surface px; px_per_notch
     *  0 when the platform sent none. */
    float scroll_dx;
    float scroll_dy;
    int px_per_notch;
    int trackpad;
    int flipped;
    /** Ctrl (Command on a Mac) is held. */
    int ctrl;
    /** The pinch (LibToriRS_Input pinch_*), scale 0 when none. */
    float pinch_scale;
    int pinch_x;
    int pinch_y;
    int pinch_from_wheel;
};

/**
 * Route one frame's wheel, exact scroll and pinch.
 *
 * Over a MODELVIEW the editor's pointer convention (editor/editor_pointer.h)
 * reads the whole frame, and the panel under it never scrolls: a measured
 * pinch and Ctrl+wheel zoom (TORIRS_CHROME_EVENT_VIEW_ZOOM), a trackpad's
 * two-finger scroll orbits (TORIRS_CHROME_EVENT_VIEW_ORBIT, the fingers'
 * travel like a pan's), and a plain wheel zooms, a notch away from the user
 * closer. Elsewhere, in this order:
 *
 *  1. a pinch goes to the GRAPH under its centre; taken, and the pinch came
 *     with a wheel echo (a browser's ctrl+wheel, a touch pinch's notches),
 *     that echo is spent;
 *  2. ctrl+wheel over a GRAPH is a pinch about the pointer:
 *     TORIRS_CHROME_PINCH_WHEEL_STEP ^ notches, the exact deltas when the
 *     platform sent them (so a fraction of a notch is a fraction of the
 *     ratio), a notch away from the user closer, the way the plain wheel
 *     zooms every well;
 *  3. a TRACKPAD's exact scroll over a GRAPH is GRAPH_SCROLL, and over a
 *     panel's rows it scrolls the panel by those pixels
 *     (ToriRSChrome_Scroll); either way the integer notches rounded out of
 *     it are spent, so one motion is never applied twice;
 *  4. whatever wheel is left goes to ToriRSChrome_MouseWheel, as before.
 *
 * A mouse wheel is not a trackpad: a platform that sends a notch as both the
 * integer wheel and an exact scroll (Windows pushes 48 px beside each notch)
 * has the exact half ignored at step 3 and the notch applied once at step 4.
 * @return 1 when the chrome took any of it (the caller marks the frame's
 * input consumed, so the camera behind stays still).
 */
int
ToriRSChrome_WheelFrame(struct ToriRSChrome* ui, struct ToriRSChromeWheelFrame const* frame);

/**
 * A double middle-click at surface (x, y): when a MODELVIEW is there (and no
 * modal over it), queue TORIRS_CHROME_EVENT_VIEW_RESET for it. The chrome
 * never sees the middle button itself; the host's middle-drag does.
 * @return 1 when a view took it.
 */
int
ToriRSChrome_ViewReset(struct ToriRSChrome* ui, int x, int y);

/** enum ToriRSChromeGestureKind: struct ToriRSChromeGesture::kind, and the
 *  executor's TORIRS_CHROME_INTENT_GESTURE numbering. Not the input's
 *  enum LibToriRS_GestureKind (PAN is 0 there): Editor_UiGesture maps it. */
enum ToriRSChromeGestureKind
{
    TORIRS_CHROME_GESTURE_PAN = 1,
    TORIRS_CHROME_GESTURE_PINCH = 2,
    TORIRS_CHROME_GESTURE_TWIST = 3,
};

/** enum ToriRSChromeGesturePhase (the input's enum LibToriRS_GesturePhase
 *  in the same order; Editor_UiGesture maps it). */
enum ToriRSChromeGesturePhase
{
    TORIRS_CHROME_GESTURE_BEGIN = 0,
    TORIRS_CHROME_GESTURE_UPDATE = 1,
    TORIRS_CHROME_GESTURE_END = 2,
};

/**
 * One gesture frame (workbench design section 14: TORIRS_CMD_GESTURE_PAN /
 * PINCH / TWIST), surface pixels. The chrome's own copy of the bus's struct
 * LibToriRS_Gesture (in whole pixels and q16), as ToriRSChromeWheelFrame is of the
 * input's wheel: ui/ includes nothing of input/.
 */
struct ToriRSChromeGesture
{
    /** enum ToriRSChromeGestureKind. */
    int kind;
    int x;
    int y;
    /** PAN: surface px since the last frame, and the fingers. */
    int dx;
    int dy;
    int fingers;
    /** PINCH: the ratio since the last frame, 65536 = 1, > 1 apart. */
    int scale_q16;
    /** TWIST: radians since the last frame, 65536 = 1. */
    int radians_q16;
    /** enum ToriRSChromeGesturePhase. */
    int phase;
};

/**
 * Route one gesture frame to the widget under (x, y) (design section 14's
 * table and its touch rules):
 *
 *   GRAPH       PAN is a scroll (TORIRS_CHROME_EVENT_GRAPH_SCROLL, the
 *               content following the fingers), PINCH a continuous pinch
 *               about (x, y) through ToriRSChrome_Pinch; TWIST nothing.
 *   MODELVIEW   PAN orbits (TORIRS_CHROME_EVENT_VIEW_ORBIT: dx yaw, dy
 *               pitch), PINCH zooms (TORIRS_CHROME_EVENT_VIEW_ZOOM), TWIST
 *               orbits the yaw (VIEW_ORBIT's value, radians q16) -- the
 *               design's Turn row, "preview: orbit". A two-finger PAN
 *               orbits rather than panning the well: the Preview's camera
 *               is a turntable with no pan (MAPED_STATUS records it).
 *   VLIST, CODE a two-finger PAN scrolls by PIXELS (the rows move under the
 *               fingers; a part row is kept for the next frame); TEXTAREA
 *               scrolls its lines the same way when they overflow it.
 *   anything    else on a panel (a TREE's rows, a SLIDER, the panel body):
 *               a two-finger PAN scrolls the panel by pixels.
 *
 * A PINCH or TWIST anywhere but a GRAPH or MODELVIEW is ignored -- a list
 * zooms nothing, and a stray second finger must never jump it -- and a
 * one-finger PAN is the pointer's (the touch layer drags it already); both
 * still count as taken over a panel, so the World behind stays still. An
 * open modal swallows every frame.
 *
 * @return 1 when the chrome took the frame (it was over chrome), 0 when it
 * is the caller's (the World's).
 */
int
ToriRSChrome_Gesture(struct ToriRSChrome* ui, struct ToriRSChromeGesture const* gesture);

/**
 * The same, addressed at `widget` by an executor that hit-tested it itself
 * (TORIRS_CHROME_INTENT_GESTURE: a browser's touch or gesture events on the
 * DOM well). `gesture`'s x, y are WIDGET-local logical units, dx, dy logical
 * px. @return 1 when the widget's kind takes that gesture.
 */
int
ToriRSChrome_GestureWidget(
    struct ToriRSChrome* ui,
    int widget,
    struct ToriRSChromeGesture const* gesture);

/**
 * Move model focus to `widget` and place its caret, compare-then-set.
 *
 * Native presenters use this instead of assigning `focus` directly so both
 * the old and new rows are dirtied for a retained surface repaint. `widget`
 * may be -1 to release focus. Returns 1 only when focus or caret changed.
 */
int
ToriRSChrome_FocusWidget(struct ToriRSChrome* ui, int widget, int caret);

/** Insert a printable byte into the focused input. @return 1 if consumed. */
int
ToriRSChrome_KeyChar(struct ToriRSChrome* ui, int ch);

/**
 * @param key enum ToriRSChromeKey. @return 1 if consumed.
 *
 * Escape with a dropdown list, a menu or a colour popup open closes it and is
 * consumed, whatever holds the focus -- before a focused field or a dialog
 * sees the key.
 */
int
ToriRSChrome_KeyEdit(struct ToriRSChrome* ui, int key);

/**
 * The focused widget when it is a text field the keyboard edits in place --
 * a TEXTINPUT, a TEXTAREA or a COLORPICK's hex -- else -1. What a host asks
 * before it runs a clipboard chord: ToriRSChrome_Text of the answer is the
 * field's whole content.
 */
int
ToriRSChrome_InputFocused(struct ToriRSChrome const* ui);

/**
 * Select the whole content of the focused text field (Ctrl+A, and what a
 * double-click in a one-line field does). The caret goes to the end.
 * @return 1 when a text field holds the focus, 0 when there is nothing to
 * select in. @see ToriRSChrome::select_all for the model.
 */
int
ToriRSChrome_InputSelectAll(struct ToriRSChrome* ui);

/** Whether the focused text field's content is all selected. */
int
ToriRSChrome_InputAllSelected(struct ToriRSChrome const* ui);

/**
 * Insert `text` into the focused text field at the caret -- a paste. With
 * the content all selected it replaces it.
 *
 * What the field cannot hold is not inserted: the text is cut at the field's
 * capacity (TORIRS_CHROME_INPUT_MAX - 1 bytes in all), bytes outside
 * printable ASCII are dropped the way ToriRSChrome_KeyChar refuses them, and
 * a run of tabs, line breaks or other control characters becomes ONE space
 * inside the text and nothing at either end of it (a line copied from a text
 * editor brings its line end along) -- in a TEXTAREA a line break stays a
 * line break. A COLORPICK's hex is committed by Enter or by leaving the
 * field, as when it is typed.
 *
 * @return the bytes inserted; 0 when no text field holds the focus or
 * nothing fitted -- and then nothing changed, a selection included.
 */
int
ToriRSChrome_InputInsertText(struct ToriRSChrome* ui, char const* text);

/**
 * Handle of the widget activated since the last call (menu item clicked,
 * checkbox toggled, input committed with Enter), then clears it. -1 = none.
 */
int
ToriRSChrome_TakeActivated(struct ToriRSChrome* ui);

/**
 * Was the activation just drained a LISTROW's ACTION -- its settings
 * affordance -- rather than its switch? Valid immediately after
 * ToriRSChrome_TakeActivated, and 0 for every other widget kind.
 */
int
ToriRSChrome_ActivationWasAction(struct ToriRSChrome const* ui);

/**
 * Was the CUSTOM activation just drained a SECONDARY click?
 *
 * Valid immediately after ToriRSChrome_TakeActivated, exactly like
 * ToriRSChrome_ActivationWasAction, and 0 for a primary click and for every
 * non-custom widget.
 */
int
ToriRSChrome_ActivationWasMenu(struct ToriRSChrome const* ui);

/** Whether the activation just drained was a CUSTOM well and its coordinates. */
int
ToriRSChrome_ActivationWasCustom(
    struct ToriRSChrome const* ui,
    int* out_x,
    int* out_y,
    uint32_t* out_selection_generation,
    uint32_t* out_widget_serial);

/* ---- display list ------------------------------------------------------- */

/**
 * Relayout every visible panel and rebuild the display list, but only if
 * something changed. @return 1 when it rebuilt, 0 when the cached list stood.
 */
int
ToriRSChrome_Build(struct ToriRSChrome* ui);

/** The display list. Valid until the next Build. */
struct ToriRSChromePrim const*
ToriRSChrome_Prims(struct ToriRSChrome const* ui, int* out_count);

/**
 * The index in the display list where the overlay prims begin (the open
 * dropdown list, the colour popup, the tooltip): every prim before it is a
 * panel's. A presenter that adds its own drawing over the panels -- the
 * plugin page's custom wells -- inserts it HERE, or an open list is drawn
 * under the well beside its button. Equal to the count when none is up.
 */
int
ToriRSChrome_OverlayPrimStart(struct ToriRSChrome const* ui);

/** @return 1 and writes the invalid region when there is one. */
int
ToriRSChrome_Damage(struct ToriRSChrome const* ui, struct ToriRSChromeRect* out);

void
ToriRSChrome_DamageClear(struct ToriRSChrome* ui);


/* ---- the editor widgets ---------------------------------------------------
 *
 * TREE, VLIST, ICONBUTTON (and the TOOLBAR panel), SLIDER, RADIO, CODE,
 * GRAPH, plus three things that are not widgets of their own: MODAL and
 * docking/SPLITTER are panel properties, TOOLTIP a property every widget has.
 * Each follows the pattern every older kind does: an add call, compare-then-set
 * setters, a prim emitter in Build, an intent in the executor seam
 * (torirs_chrome_exec.h) and a command in its stream. None of them keeps a
 * pointer the caller owns past the call that handed it over.
 */

/**
 * The baked size of an editor skin slot at 1x (the icons, radio, slider and
 * glyph slots). The module links no bake, so it carries the sizes the recipe
 * produced; test-chrome-widgets checks them against the bake. @return 0 for a
 * slot it has no size for.
 */
int
ToriRSChrome_SkinSlotSize(int slot, int* out_w, int* out_h);

/** Mark one baked skin slot as uploaded (or not). */
void
ToriRSChrome_SetSkinAvailable(struct ToriRSChrome* ui, int slot, int available);

/** Whether skin slot `slot` (an enum ToriRSChromeSkinSlot) was marked
 *  uploaded. */
int
ToriRSChrome_SkinAvailable(struct ToriRSChrome const* ui, int slot);

/**
 * The host's clock, for the tooltip delay. ui/ owns no clock, the same way the
 * caret blink is app-driven. Call once a frame; a frame where the hover has
 * sat on one widget for TORIRS_CHROME_TOOLTIP_DELAY_MS shows its tooltip.
 *
 * Not over the text field (or code view) that holds the keyboard: its
 * tooltip is taken down when it gets the focus and stays down until it gives
 * the focus up, so it never covers what is being typed against.
 *
 * The same clock times the double-clicks (a title bar's, a text field's): a
 * host that never calls this has neither.
 */
void
ToriRSChrome_Tick(struct ToriRSChrome* ui, int64_t now_ms);

/** Hover text for `widget` ("" or NULL clears it). Copied, 63 bytes. */
void
ToriRSChrome_SetTooltip(struct ToriRSChrome* ui, int widget, char const* text);

/**
 * The text `widget`'s tooltip shows, without the chord it ends with: its own
 * tip, else an ICONBUTTON's label; a BUTTON whose caption the last Build
 * elided leads with the caption whole ("Redo: Redo the step undone last"), or
 * shows the caption alone when it has no tip. Copied into `out`.
 * @return 1, or 0 and `out` "" when the widget shows no tooltip.
 */
int
ToriRSChrome_TooltipText(struct ToriRSChrome const* ui, int widget, char* out, int out_size);

/**
 * The chord `widget`'s tooltip ends with, drawn as a keycap after the text
 * ("text  [chord]"); the tooltip box widens for it. "" clears it, and a BUTTON
 * or ICONBUTTON then falls back to the chord it wears. Copied, 23 bytes; sent
 * as WIDGET_TOOLTIP's `text`. A widget with no tooltip text shows none.
 */
void
ToriRSChrome_SetTooltipChord(struct ToriRSChrome* ui, int widget, char const* chord);

/**
 * The oldest truncation record the host has not drained: 1 and `*out`, or 0
 * and `*out` zeroed when there is none. @see struct ToriRSChromeTruncation.
 */
int
ToriRSChrome_TakeTruncation(struct ToriRSChrome* ui, struct ToriRSChromeTruncation* out);

/** Records the ring overwrote before they were drained, since the last call;
 *  clears the count. */
int
ToriRSChrome_TakeTruncationsDropped(struct ToriRSChrome* ui);

/** "label", "text", "tooltip", "chord" or "tooltip chord", for a console line. */
char const*
ToriRSChrome_TruncationFieldName(int field);

/** The tooltip currently shown, or -1. */
int
ToriRSChrome_TooltipWidget(struct ToriRSChrome const* ui);

/* TREE */
int
ToriRSChrome_TreeRow(
    struct ToriRSChrome* ui, int panel, char const* label, int depth, int expander);
/** enum ToriRSChromeTreeExpander. */
void
ToriRSChrome_TreeSetExpander(struct ToriRSChrome* ui, int widget, int expander);
int
ToriRSChrome_TreeExpander(struct ToriRSChrome const* ui, int widget);
/** Select one row (checked) and clear the panel's other tree rows. */
void
ToriRSChrome_TreeSelect(struct ToriRSChrome* ui, int widget);
/** The activation just drained was a TREE row's EXPANDER, not its body. */
int
ToriRSChrome_ActivationWasExpand(struct ToriRSChrome const* ui);

/* VLIST */
/** `rows` visible rows (clamped to 1..TORIRS_CHROME_VROW_WINDOW_MAX), and
 *  `row_count` rows in all. -1 when the row pool cannot hold `rows` more. */
int
ToriRSChrome_VList(
    struct ToriRSChrome* ui, int panel, char const* label, int rows, int row_count);
void
ToriRSChrome_VListSetCount(struct ToriRSChrome* ui, int widget, int row_count);
/**
 * Show `rows` rows at once: clamped to 1..the `rows` the list was made with,
 * which is what it reserved from the row pool and all it can ever show. The
 * list's row grows or shrinks by whole rows and its panel is laid out again;
 * the scroll is clamped to the new window, and every visible row asks the
 * host for its text again (ToriRSChrome_VListNeedsRows).
 *
 * For a list that fills the height its panel has: make it with the most rows
 * it should ever show, and set this from the panel's height each time that
 * moves. `widget` must be a live VLIST or CODE. A DOM presentation keeps the
 * window it was added with: `rows` rides WIDGET_ADD and nothing after.
 */
void
ToriRSChrome_VListSetRows(struct ToriRSChrome* ui, int widget, int rows);
/** The height one row of a VLIST takes, in surface pixels at the chrome's
 *  scale: what a host divides a panel's spare height by. */
int
ToriRSChrome_VListRowHeight(struct ToriRSChrome const* ui);
/**
 * The box of absolute row `row` of a VLIST or CODE in surface pixels, as the
 * last Build laid the list out: the rows run down from the top of the list's
 * box, under its caption and header. 1 with `*out` set; 0 for a row outside
 * the window the list shows (scroll to it first) or a list with no box yet.
 * For a program pressing a row by number: the agent server computed this
 * itself from the foot of the widget and was wrong for every list with a
 * header or a caption (2026-11-09).
 */
int
ToriRSChrome_VListRowRect(struct ToriRSChrome const* ui, int widget, int row, struct ToriRSChromeRect* out);
/** First visible row, clamped to the count. */
void
ToriRSChrome_VListSetScroll(struct ToriRSChrome* ui, int widget, int first);
void
ToriRSChrome_VListSetSelected(struct ToriRSChrome* ui, int widget, int row);
int
ToriRSChrome_VListSelected(struct ToriRSChrome const* ui, int widget);
/** The rows on screen: [*out_first, *out_first + *out_count). 0 when none. */
int
ToriRSChrome_VListWindow(
    struct ToriRSChrome const* ui, int widget, int* out_first, int* out_count);
/** 1 when some visible row has no text for its current index yet. */
int
ToriRSChrome_VListNeedsRows(struct ToriRSChrome const* ui, int widget);
/** Text of absolute row `row`, compare-then-set; ignored when off screen. */
void
ToriRSChrome_VListSetRow(struct ToriRSChrome* ui, int widget, int row, char const* text);

/**
 * VLIST CELLS (workbench 6.2, the Catalog as a loc finder): a VLIST whose rows
 * are cells, not one string. Same window, pool and commands as a VLIST; only
 * the reading of a row's text differs. A row is up to five fields split by
 * TORIRS_CHROME_CELL_SEP:
 *
 *   sprite  decimal scene sprite id of a 16 x 16 picture the host rendered;
 *           "" or 0 draws the empty cell (a picture still to come, the web)
 *   name    the row ink, ellipsised to what the keycaps and the right field
 *           leave (never clipped, rule R2)
 *   dim     dimmed after the name, ellipsised first, dropped when no room
 *   keys    keycap captions split by spaces, at most TORIRS_CHROME_CELL_KEYS_MAX,
 *           in a column of their own; each is a CELL a click picks (1-based;
 *           the row body is cell 0). Keys that do not fit end in "+n", which
 *           is no cell
 *   right   right-aligned and dimmed in a column wide enough for six digits
 *
 * The label is the header row in the same format (its sprite ignored): each
 * field drawn dimmed at its column. Cells is SHAPE: decided at the add, it
 * rides WIDGET_ADD (`w` = TORIRS_CHROME_VLIST_CELLS), and a PICK intent's `x`
 * carries the cell.
 */
#define TORIRS_CHROME_CELL_SEP '\x1f'
#define TORIRS_CHROME_CELL_SEP_STR "\x1f"
#define TORIRS_CHROME_CELL_KEYS_MAX 8
/*
 * Workbench 6.8 (the command palette, the Hotkeys panel):
 *   - a sprite field of "-" is a row with no picture well at all (the name
 *     starts where the well would): a list of actions has no pictures;
 *   - a SIXTH field, the mark: "!" draws the name, the dim part and the
 *     keycaps' captions in TORIRS_CHROME_CELL_MARK_INK (a clash, a refusal),
 *     "*" the name in the accent (the row being captured); anything else, or
 *     none, the usual inks.
 */
/** The shape bits (WIDGET_ADD `w` of a VLIST): its rows are cells; and,
 *  with CELLS, the keycap column is half the row, uncapped
 *  (ToriRSChrome_VListCellsWide; the Hotkeys panel's two chord cells). */
#define TORIRS_CHROME_VLIST_CELLS 0x1
#define TORIRS_CHROME_VLIST_CELLS_WIDE 0x2
#define TORIRS_CHROME_CELL_NO_SPRITE "-"
#define TORIRS_CHROME_CELL_MARK_ALERT '!'
#define TORIRS_CHROME_CELL_MARK_ACCENT '*'
#define TORIRS_CHROME_CELL_MARK_INK 0xFF5555u
int
ToriRSChrome_VListCells(
    struct ToriRSChrome* ui, int panel, char const* label, int rows, int row_count);
/** A cells list whose keycap column is half the row, not capped at 96 px:
 *  rows of whole chords (TORIRS_CHROME_VLIST_CELLS_WIDE rides WIDGET_ADD). */
int
ToriRSChrome_VListCellsWide(
    struct ToriRSChrome* ui, int panel, char const* label, int rows, int row_count);
/** The cell the last pick of a cells list landed on: 0 the row body, n the
 *  n-th keycap (1-based). 0 for a plain list. */
int
ToriRSChrome_VListPickedCell(struct ToriRSChrome const* ui, int widget);
/** The row under the pointer (-1 none) and, for a cells list, the cell
 *  there (0 the body, n the n-th keycap): what a host's hover tooltip says. */
int
ToriRSChrome_VListHoverRow(struct ToriRSChrome const* ui, int widget, int* out_cell);

/* ICONBUTTON */
int
ToriRSChrome_IconButton(struct ToriRSChrome* ui, int panel, int skin_slot, char const* label);
void
ToriRSChrome_IconButtonSetIcon(struct ToriRSChrome* ui, int widget, int skin_slot);
/**
 * The icon an ICONBUTTON draws under a theme that has an icon face
 * (ToriRSChromeTheme::font_icon): `icon` is a TORIRS_CHROME_ICON_* string
 * (src/ui/torirs_chrome_icons.h), one byte. "" clears it.
 *
 * Under such a theme the glyph is drawn centred in the button in `text`
 * (`accent` when the button is checked, `text_dim` when it is disabled), over
 * a `selection_bg` backing when checked and a `row_hover` one under the
 * pointer, and the chord badge is the bare chord in `text_dim` in the
 * corner. Under any other theme -- and for a button never given a glyph --
 * the skin slot draws as it always did. `widget` must be a live ICONBUTTON.
 * Model state: no command carries it.
 */
void
ToriRSChrome_IconButtonSetGlyph(struct ToriRSChrome* ui, int widget, char const* icon);
/**
 * The chord an ICONBUTTON wears as a badge: Small face, over a black plate, in
 * the icon box's bottom-right corner. "" clears it; copied, 23 bytes;
 * `widget` must be a live ICONBUTTON. Journalled as WIDGET_CHORD.
 */
void
ToriRSChrome_IconButtonSetChord(struct ToriRSChrome* ui, int widget, char const* chord);

/* SLIDER */
int
ToriRSChrome_Slider(
    struct ToriRSChrome* ui,
    int panel,
    char const* label,
    int min,
    int max,
    int value,
    int step);
void
ToriRSChrome_SliderSetRange(struct ToriRSChrome* ui, int widget, int min, int max, int step);
/** Clamped to the range and snapped to the step. */
void
ToriRSChrome_SliderSet(struct ToriRSChrome* ui, int widget, int value);
int
ToriRSChrome_SliderValue(struct ToriRSChrome const* ui, int widget);

/* RADIO */
int
ToriRSChrome_Radio(
    struct ToriRSChrome* ui, int panel, char const* label, int group, int checked);
/** Choose `widget` and clear the rest of its group. */
void
ToriRSChrome_RadioSelect(struct ToriRSChrome* ui, int widget);

/* CODE */
/** `rows` visible lines, `line_count` lines in all. -1 when the pool is full. */
int
ToriRSChrome_Code(
    struct ToriRSChrome* ui, int panel, char const* label, int rows, int line_count);
/** Text of line `line`; the CODE counterpart of VListSetRow (and the count,
 *  scroll, window and needs-rows calls are VLIST's, which CODE shares). */
void
ToriRSChrome_CodeSetLine(struct ToriRSChrome* ui, int widget, int line, char const* text);
/** Caret at (line, col); scrolls the window to keep it visible. */
void
ToriRSChrome_CodeSetCaret(struct ToriRSChrome* ui, int widget, int line, int col);
/** Drop every highlight span of `widget`. */
void
ToriRSChrome_CodeClearSpans(struct ToriRSChrome* ui, int widget);
/**
 * Line `line`'s highlight: colour bytes [start, start + len) of it, for each
 * entry. Compare-then-set PER LINE, so a host that re-highlights the visible
 * lines every frame records only the lines whose colouring moved. Copied.
 * @return 0 when the span pool cannot hold them (the line keeps its old ones).
 */
int
ToriRSChrome_CodeSetLineSpans(
    struct ToriRSChrome* ui,
    int widget,
    int line,
    struct ToriRSChromeSpanInput const* spans,
    int count);

/* GRAPH */
/** A well `height` chrome pixels tall (non-positive: TORIRS_CHROME_M_CUSTOM_H). */
int
ToriRSChrome_Graph(struct ToriRSChrome* ui, int panel, char const* label, int height);
/**
 * Draw the well bare: no fill, no border, and `height` chrome pixels tall
 * exactly, without the least height a framed well has. For a well that is a
 * row of the host's own controls (the editor's chip strips): framed, one line
 * of chips sat in a 48 px box, two thirds of it empty, and a panel of four
 * strips was a stack of empty boxes (2026-11-09). `bare` 0 puts the frame and
 * the clamp back.
 */
void
ToriRSChrome_GraphSetBare(struct ToriRSChrome* ui, int widget, int bare, int height);
/**
 * Say whether the well uses the wheel itself. Off (the default), a wheel or
 * a trackpad scroll over the well scrolls the PANEL the well sits in, as it
 * does over a label -- a well of swatches or thumbnails is a picture in a
 * page, and a page whose pictures swallow the wheel cannot be scrolled with
 * the pointer anywhere but on its text (the map editor's Palette, 2026-11-11:
 * 1,200 px of wells in a 270 px window). On, the well gets GRAPH_WHEEL and
 * GRAPH_SCROLL wherever it is: a map that zooms, a tile grid that pages.
 *
 * Two things reach a well either way: ctrl+wheel (a pinch about the pointer),
 * and the wheel over a well whose panel has nothing to scroll.
 */
void
ToriRSChrome_GraphSetWheel(struct ToriRSChrome* ui, int widget, int on);
/** Restate the well's whole picture: Begin, then items, then End. End compares
 *  against the previous picture, so restating the same one records nothing. */
void
ToriRSChrome_GraphBegin(struct ToriRSChrome* ui, int widget);
int
ToriRSChrome_GraphRect(
    struct ToriRSChrome* ui,
    int widget,
    int x,
    int y,
    int w,
    int h,
    uint32_t color,
    int filled,
    int key);
int
ToriRSChrome_GraphLine(
    struct ToriRSChrome* ui, int widget, int x0, int y0, int x1, int y1, uint32_t color);
int
ToriRSChrome_GraphText(
    struct ToriRSChrome* ui, int widget, int x, int baseline, uint32_t color, char const* text);
/** A scene sprite the host rendered, stretched over (x, y, w, h), `trans`
 *  0 opaque .. 255 invisible. `version` is the host's count of pictures put
 *  under that id (kept in the item's colour): a new picture under the same
 *  id with the same version would not be noticed by the item hash. */
int
ToriRSChrome_GraphImage(
    struct ToriRSChrome* ui, int widget, int x, int y, int w, int h, int scene_id, int trans, uint32_t version);
void
ToriRSChrome_GraphEnd(struct ToriRSChrome* ui, int widget);
/** Topmost keyed rect under well-local (x, y), 0 for none. */
int
ToriRSChrome_GraphKeyAt(struct ToriRSChrome const* ui, int widget, int x, int y);
/**
 * Where the pointer is in GRAPH `widget`'s well NOW: 1 and the well-local
 * point (what a GRAPH_HOVER carries), 0 when the pointer is not over the
 * well as it is laid out this frame (elsewhere, off its visible part, or on
 * something drawn over it).
 *
 * A GRAPH_HOVER is sent when the KEY under the pointer changes, which is what
 * a well of keyed items wants. A well that draws a grid of unkeyed cells (the
 * Square map's empty squares) hears nothing as the pointer crosses them, and
 * nobody hears anything when the layout moves the well under a still pointer:
 * such a well asks here, once a tick.
 */
int
ToriRSChrome_GraphPointer(struct ToriRSChrome const* ui, int widget, int* out_x, int* out_y);

/* Events: GRAPH gestures and CODE edits, oldest first. */
/** Pop one queued event into `out`. @return 0 when none. */
int
ToriRSChrome_TakeEvent(struct ToriRSChrome* ui, struct ToriRSChromeEvent* out);
/** Whether an event was dropped since the last call (and clear the flag). */
int
ToriRSChrome_TakeEventOverflow(struct ToriRSChrome* ui);
/** Queue one event (the intent seam's way in; also what native input uses). */
int
ToriRSChrome_PushEvent(struct ToriRSChrome* ui, struct ToriRSChromeEvent const* event);

/* MAXIMISE */
/** Two presses on a title bar this close in time (the chrome's own clock,
 *  ToriRSChrome_Tick -- a host that never ticks it gets none) and place
 *  (chrome px at scale 1) are a double-click. */
#define TORIRS_CHROME_DOUBLE_CLICK_MS 400
#define TORIRS_CHROME_DOUBLE_CLICK_SLOP 4
/**
 * A title bar was double-clicked since the last call: the panel, or -1. The
 * press that completes it is consumed (no drag starts). What it means is the
 * host's: the editor maximises the panel, or restores it.
 */
int
ToriRSChrome_TakeTitleDoubleClick(struct ToriRSChrome* ui);
/**
 * A title bar was clicked since the last call -- pressed and released with
 * the panel not moved past TORIRS_CHROME_DOUBLE_CLICK_SLOP -- the panel, or
 * -1. The first press of a double-click is reported here too (the second is
 * the double-click, never a click); a drag that moved the panel is not.
 */
int
ToriRSChrome_TakeTitleClick(struct ToriRSChrome* ui);
/**
 * Maximise `panel` to `area` (surface px): the box it has now is kept (or,
 * already maximised, kept as it was -- this is also how a host refits it to
 * a resized surface), the panel takes `area` as a user-placed, scrolling box,
 * and it is drawn over and hit before every other non-modal panel. Another
 * maximised panel is restored first: one at a time.
 */
void
ToriRSChrome_PanelMaximise(struct ToriRSChrome* ui, int panel, struct ToriRSChromeRect area);
/** Put a maximised panel back in the box it had. Not maximised: nothing. */
void
ToriRSChrome_PanelRestore(struct ToriRSChrome* ui, int panel);
int
ToriRSChrome_PanelIsMaximised(struct ToriRSChrome const* ui, int panel);
/**
 * A maximised panel's kept box: position, fixed size (0 = sized to its
 * content) and user_placed, as ToriRSChrome_PanelRestore will put them back.
 * @return 0 (outputs untouched) when the panel is not maximised.
 */
int
ToriRSChrome_PanelRestoreBox(
    struct ToriRSChrome const* ui,
    int panel,
    int* out_x,
    int* out_y,
    int* out_fixed_w,
    int* out_fixed_h,
    int* out_user_placed);

/* MODAL */
/**
 * While a visible panel is modal it is drawn last, over a veil across the
 * surface, and it alone receives the pointer and the keyboard: a click
 * anywhere else is consumed into nothing (WantsPointer answers 1 everywhere),
 * focus outside it is released, and Escape closes it. The unsaved-edit guard,
 * a confirm-delete and a RUN failure are this.
 */
void
ToriRSChrome_PanelSetModal(struct ToriRSChrome* ui, int panel, int modal);
/** A WINDOW panel `width` wide, modal, closable, centred on the surface. */
int
ToriRSChrome_ModalAdd(struct ToriRSChrome* ui, char const* title, int width);
/** The topmost visible modal panel, or -1. */
int
ToriRSChrome_ModalPanel(struct ToriRSChrome const* ui);

/* Snapping */
/**
 * Snap floating panels when the user lets go of them. On the release of a
 * title-bar drag the panel's left and top edges (or its right and bottom
 * ones) go to the nearest edge of the surface or of a visible neighbour
 * within `tolerance` pixels -- abutting it, or aligned with it when the two
 * sit side by side -- and otherwise to the nearest multiple of `grid`. On the
 * release of a resize grip the dragged right and bottom edges snap the same
 * way, and otherwise the size rounds to the grid. Nothing snaps mid-gesture.
 * `grid` 0 turns snapping off; a negative value is a caller bug.
 */
void
ToriRSChrome_SetSnap(struct ToriRSChrome* ui, int grid, int tolerance);

/* Docking and splitters */
/** enum ToriRSChromeDock; `size` the docked extent (ignored for FILL/NONE). */
void
ToriRSChrome_PanelSetDock(struct ToriRSChrome* ui, int panel, int dock, int size);
void
ToriRSChrome_PanelSetDockSize(struct ToriRSChrome* ui, int panel, int size);
/**
 * The docked layout as text, "title=dock:size;..." for each docked panel, for
 * the host to keep in its per-view user prefs. @return bytes written (without
 * the terminator), or -1 when `cap` was too small.
 */
int
ToriRSChrome_LayoutSave(struct ToriRSChrome const* ui, char* out, int cap);
/** Apply a LayoutSave string: each named panel that exists takes its dock and
 *  size. Unknown titles are ignored (a panel set changes between versions).
 *  @return how many panels it applied to. */
int
ToriRSChrome_LayoutLoad(struct ToriRSChrome* ui, char const* text);

#endif
