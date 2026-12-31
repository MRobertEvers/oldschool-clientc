#ifndef TORIDRAW_FONT_H
#define TORIDRAW_FONT_H

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

#define TORIDRAW_FONT_GLYPH_COUNT 94

/** Colour a bare `<str>` strikes with; `<str=rrggbb>` overrides it. Fixed in
 *  the reference client (deob class671), not derived from the text colour. */
#define TORIDRAW_FONT_STRIKE_DEFAULT_RGB 0x800000

uint16_t const*
ToriDraw_FontCharsetTable(void);

void
ToriDraw_FontInitCharcodeset(struct ToriDraw_Font* font);

void
ToriDraw_FontFinishDrawWidths(struct ToriDraw_Font* font);

struct ToriDraw_Font
{
    uint8_t* glyph_alpha[TORIDRAW_FONT_GLYPH_COUNT];
    int glyph_width[TORIDRAW_FONT_GLYPH_COUNT];
    int glyph_height[TORIDRAW_FONT_GLYPH_COUNT];
    /* One past the glyphs, like `advance` below: font_glyph_index answers
     * TORIDRAW_FONT_ADVANCE_ONLY_GLYPH for a character this font does not map,
     * and the draw loop reads the pen offsets before it learns the glyph has
     * no bitmap. A zero slot is what that read must find. */
    int offset_x[TORIDRAW_FONT_GLYPH_COUNT + 1];
    int offset_y[TORIDRAW_FONT_GLYPH_COUNT + 1];
    int advance[TORIDRAW_FONT_GLYPH_COUNT + 1];
    int draw_width[256];
    int line_height;
    char charcodeset[256];
    /* What a glyph_alpha byte is. 0, every cache face and every baked tier: a
     * mask, written 0 or 255. 1: coverage, 0..255, which a filtered sampler
     * must read as alpha rather than snap to solid (the chrome's faces at a
     * fractional scale or under "smooth always", ToriRSChromeGlyphs_Rasterise:
     * the vector face's antialiased outlines, or the cell path's quarter
     * coverage on one-row edges). The software blitter blends by the byte either
     * way -- a mask blends as solid -- so only the GPU paths that threshold
     * the atlas (GL3's text mode) read this. */
    int coverage;
};

void
ToriDraw_FontFree(struct ToriDraw_Font* font);

bool
ToriDraw_FontValidate(struct ToriDraw_Font* font);

int
ToriDraw_FontEvaluateColorTag(char const tag[3]);

int
ToriDraw_FontParseHexColor(
    char const* hex,
    int len);

/**
 * Length in bytes of the markup token starting at text[i], or 0 if there is no
 * token there. `*emit_char_out` receives the character the token renders as
 * (`<lt>` -> '<', `<gt>` -> '>', `<at>` -> '@') or 0 when it renders nothing.
 *
 * The grammar: `@key@` (ToriDraw_FontSetTranslation), `<lt>`, `<gt>`, `<at>`,
 * and every other `<...>` is a tag
 * (`<col=…>`, `<u>`, `<str>`, `<img=N>`, ...) that draws no characters; an
 * `<img=N>` draws its icon instead (ToriDraw_FontMarkupIconAdvance).
 *
 * Exposed because measuring text and drawing it must agree on what is markup:
 * anything that walks a string to work out how wide it will be has to skip
 * exactly the tokens the glyph walk skips. The grammar needs no font, so this
 * takes none.
 */
int
ToriDraw_FontMarkupTokenLength(
    char const* text,
    int len,
    int index,
    unsigned char* emit_char_out);

/*
 * `<img=N>` icons (deob Statics.field7115, the mod icons): one table for every
 * font, filled by the client once its sprites are resident. `pixels` is ARGB,
 * width * height, alpha 0 transparent, read by the software draw; `scene_id`
 * and `frame` name the same sprite in the scene, which is how the GPU paths
 * draw it. The table is copied; the pixels are borrowed and must outlive it.
 */
struct ToriDraw_FontIcon
{
    int width;
    int height;
    uint32_t const* pixels;
    int scene_id;
    int frame;
};

void
ToriDraw_FontSetIcons(
    struct ToriDraw_FontIcon const* icons,
    int count);

/** Icon `index`, or NULL when the table has none there. */
struct ToriDraw_FontIcon const*
ToriDraw_FontIconAt(int index);

/*
 * The `@key@` macro table (deob class202.field2713), one for every font: CS2
 * translations_set puts `key` (any case) -> `value`, translations_clear empties
 * it. Every draw expands `@key@` to the value's tags; an unknown key expands
 * to nothing. Both strings are copied.
 */
void
ToriDraw_FontSetTranslation(
    char const* key,
    char const* value);

void
ToriDraw_FontClearTranslations(void);

/** The pen advance of the markup token at text[index] when it is an `<img=N>`
 *  naming a known icon, else 0 -- for walkers that measure text themselves
 *  with ToriDraw_FontMarkupTokenLength. */
int
ToriDraw_FontMarkupIconAdvance(
    char const* text,
    int len,
    int index);

/** An icon the walk reached: its top-left, bottom on the line's baseline. */
typedef void (*ToriDraw_FontIconCallback)(
    void* ctx,
    struct ToriDraw_FontIcon const* icon,
    int x,
    int y);

typedef void (*ToriDraw_FontGlyphCallback)(
    void* ctx,
    struct ToriDraw_Font* font,
    int gi,
    int x,
    int y,
    int color_rgb);

void
ToriDraw_FontVisitGlyphs(
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int default_color_rgb,
    ToriDraw_FontGlyphCallback callback,
    void* ctx);

void
ToriDraw_FontVisitGlyphsStyled(
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int default_color_rgb,
    bool center,
    ToriDraw_FontGlyphCallback callback,
    void* ctx);

/** ToriDraw_FontVisitGlyphsStyled, plus each `<img=N>` icon to `icon_callback`
 *  (NULL: the icon still takes its width). */
void
ToriDraw_FontVisitGlyphsStyledIcons(
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int default_color_rgb,
    bool center,
    ToriDraw_FontGlyphCallback callback,
    ToriDraw_FontIconCallback icon_callback,
    void* ctx);

int
ToriDraw2D_MeasureString(
    struct ToriDraw_Font* font,
    char const* text);

/** Glyph line box height: max(offset_y + glyph_height) over drawable glyphs.
 *  Falls back to line_height (ascent) when the font has no drawable glyphs.
 *  Used by the minimenu to size rows independently of the metrics ascent. */
int
ToriDraw_FontLineBoxHeight(struct ToriDraw_Font const* font);

/** Word-wrap at max_width pixels; return widest resulting line width. */
int
ToriDraw2D_WrapMaxLineWidth(
    struct ToriDraw_Font* font,
    char const* text,
    int max_width);

/** Word-wrap at max_width pixels; return resulting line count (0 for empty text). */
int
ToriDraw2D_WrapLineCount(
    struct ToriDraw_Font* font,
    char const* text,
    int max_width);

/* Shared by software and GPU text paths. 0=none, 1=shadow, 2=outline. */
static inline int ToriDraw_FontShadowPassCount(int style)
{ return style==2 ? 4 : style ? 1 : 0; }
static inline void ToriDraw_FontShadowOffset(int style,int pass,int* x,int* y)
{
    static const int offsets[4][2]={{-1,0},{1,0},{0,-1},{0,1}};
    *x=style==2 ? offsets[pass][0] : 1;
    *y=style==2 ? offsets[pass][1] : 1;
}

/** Returns the number of opaque glyph pixels written (0 if nothing drawn). */
int
ToriDraw2D_DrawString(
    struct ToriDraw_Font* font,
    struct ToriDraw_ViewPort* view_port,
    int x,
    int y,
    char const* text,
    int color,
    bool center,
    int shadowed,
    toripixel_t* pixel_buffer);

/*
 * Plain text: one line, every byte drawn as its own glyph. Nothing is markup
 * -- `<col=...>`, `<img=N>`, `<br>`, `<lt>`, `@...@` translation keys and a
 * bare `<` all appear as typed -- and there is no line break and no rule.
 * For text the game's own interfaces did not write: the chrome's labels,
 * captions, list rows, tooltips, every string a plugin supplies (owner,
 * 2026-12-03). The game's interfaces and chat keep ToriDraw2D_DrawString.
 * Measure and draw agree: ToriDraw_FontMeasurePlain is the drawn width.
 */
int
ToriDraw_FontMeasurePlain(
    struct ToriDraw_Font* font,
    char const* text);

void
ToriDraw_FontVisitGlyphsPlain(
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int color_rgb,
    bool center,
    ToriDraw_FontGlyphCallback callback,
    void* ctx);

/** ToriDraw2D_DrawString for plain text. */
int
ToriDraw2D_DrawStringPlain(
    struct ToriDraw_Font* font,
    struct ToriDraw_ViewPort* view_port,
    int x,
    int y,
    char const* text,
    int color,
    bool center,
    int shadowed,
    toripixel_t* pixel_buffer);

/**
 * Scale every later text draw on this thread from layout to buffer pixels:
 * positions, advances and line heights stay in layout units, glyphs and rules
 * land at buf/layout their size, and the view port's clip is read as buffer
 * pixels. Equal sizes restore 1:1. A renderer sets it around its 2D pass.
 */
void
ToriDraw2D_FontSetOutputScale(int buf_w, int layout_w, int buf_h, int layout_h);

enum
{
    TORIDRAW_FONT_BOX_MAX_LINES = 64,
};

/** What the markup tags have set at a point in a string: the glyph colour and
 *  the two rule colours, where -1 means that rule is off. */
struct ToriDraw_FontStyle
{
    int color;
    int underline;
    int strike;
};

/** One drawable line of a laid-out text box: `x`,`y` are the glyph-walk
 *  origin, the same x/y ToriDraw_FontVisitGlyphs and ToriDraw2D_DrawString's
 *  internals take. `text` is NOT NUL-terminated at `len`.
 *
 *  `style` is what the line starts in. A line the box wrapped onto carries on
 *  in the style the line before it ended in -- the green of a "Did you know?"
 *  message stays green past the wrap -- and only a `<br>` (or newline) puts
 *  it back to the box colour. Draw the line from `style`, never from the box
 *  colour alone. */
struct ToriDraw_FontBoxLine
{
    char const* text;
    int len;
    int x;
    int y;
    struct ToriDraw_FontStyle style;
};

/**
 * Where every line of a widget text box goes (OSRS drawLines semantics):
 * `<br>`/newline splits, auto-wrap when the box is tall enough, then x/y
 * alignment. Lines that draw nothing -- `"Game<br> "`'s second line -- are
 * counted for alignment but not written to `out`. Returns the number written,
 * at most TORIDRAW_FONT_BOX_MAX_LINES. `color` is the box's colour: each
 * line's `style` starts from it, and `</col>` returns to it.
 *
 * This is the only copy of the box layout. Every renderer, software or GPU,
 * places box text through it; a renderer-local copy drifts, and the drift is
 * a label that sits somewhere else on one renderer.
 */
int
ToriDraw2D_LayoutStringBox(
    struct ToriDraw_Font* font,
    int x,
    int y,
    int w,
    int h,
    char const* text,
    int color,
    int x_align,
    int y_align,
    int line_height,
    struct ToriDraw_FontBoxLine out[TORIDRAW_FONT_BOX_MAX_LINES]);

/**
 * Walk one laid-out box line's glyphs from the style it starts in, the pen at
 * (`line->x + dx`, `line->y + dy`) -- dx/dy are a shadow pass's offset.
 * `color` is the box's colour, the one `</col>` returns to; it must be the
 * same `color` the layout was given.
 */
void
ToriDraw_FontVisitBoxLine(
    struct ToriDraw_Font* font,
    struct ToriDraw_FontBoxLine const* line,
    int dx,
    int dy,
    int color,
    ToriDraw_FontGlyphCallback callback,
    ToriDraw_FontIconCallback icon_callback,
    void* ctx);

/** Multi-line widget text with box alignment (OSRS drawLines semantics). */
int
ToriDraw2D_DrawStringBox(
    struct ToriDraw_Font* font,
    struct ToriDraw_ViewPort* view_port,
    int x,
    int y,
    int w,
    int h,
    char const* text,
    int color,
    int x_align,
    int y_align,
    int line_height,
    int shadowed,
    toripixel_t* pixel_buffer);

#endif
