#include "toridraw_font.h"
#include "toridraw_alloc.h"

#include "osrs/colors.h"

#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define TORIDRAW_FONT_ADVANCE_ONLY_GLYPH TORIDRAW_FONT_GLYPH_COUNT

const uint16_t TORIDRAW_FONT_CHARSET[] = {
    'A',    'B', 'C',  'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M',  'N', 'O', 'P',
    'Q',    'R', 'S',  'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 'a', 'b', 'c',  'd', 'e', 'f',
    'g',    'h', 'i',  'j', 'k', 'l', 'm', 'n', 'o', 'p', 'q', 'r', 's',  't', 'u', 'v',
    'w',    'x', 'y',  'z', '0', '1', '2', '3', '4', '5', '6', '7', '8',  '9', '!', '"',
    0x00A3, '$', '%',  '^', '&', '*', '(', ')', '-', '_', '=', '+', '[',  '{', ']', '}',
    ';',    ':', '\'', '@', '#', '~', ',', '<', '.', '>', '/', '?', '\\', '|'
};

_Static_assert(
    sizeof(TORIDRAW_FONT_CHARSET) / sizeof(TORIDRAW_FONT_CHARSET[0]) == TORIDRAW_FONT_GLYPH_COUNT,
    "TORIDRAW_FONT_CHARSET must have exactly TORIDRAW_FONT_GLYPH_COUNT entries");

uint16_t const*
ToriDraw_FontCharsetTable(void)
{
    return TORIDRAW_FONT_CHARSET;
}

static int
font_index_of_char(uint8_t c)
{
    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        if( (TORIDRAW_FONT_CHARSET[i] & 0xFF) == c )
            return i;
    }
    return -1;
}

static void
font_init_charcodeset(struct ToriDraw_Font* font)
{
    for( int i = 0; i < 256; i++ )
    {
        int c = font_index_of_char((uint8_t)i);
        /* A character this font has no record for draws nothing and advances
         * like a space. It must NOT fall back to the last glyph record --
         * that slot is '|', and every unknown byte would draw a bar. */
        if( c < 0 || c >= TORIDRAW_FONT_GLYPH_COUNT )
            c = TORIDRAW_FONT_ADVANCE_ONLY_GLYPH;
        font->charcodeset[i] = (char)c;
    }
    /* The space is the one character with no glyph record: it is the
     * advance-only slot past the end of the 94 records. @see the CHARSET
     * note in 3rd/rscache dat1_pix_font.c, which this table mirrors. */
    font->charcodeset[(unsigned char)' '] = (char)TORIDRAW_FONT_ADVANCE_ONLY_GLYPH;
}

static void
font_finish_draw_widths(struct ToriDraw_Font* font)
{
    int const fallback = font->advance[8] > 0 ? font->advance[8] : 4;

    if( font->advance[TORIDRAW_FONT_ADVANCE_ONLY_GLYPH] <= 0 )
        font->advance[TORIDRAW_FONT_ADVANCE_ONLY_GLYPH] = fallback;

    for( int i = 0; i < 256; i++ )
        font->draw_width[i] = font->advance[(unsigned char)font->charcodeset[i]];

    font->draw_width[(unsigned char)' '] = font->advance[TORIDRAW_FONT_ADVANCE_ONLY_GLYPH];
}

void
ToriDraw_FontFinishDrawWidths(struct ToriDraw_Font* font)
{
    font_finish_draw_widths(font);
}

int
ToriDraw_FontEvaluateColorTag(char const tag[3])
{
    assert(tag);
    if( tag[0] == 'c' && tag[1] == 'y' && tag[2] == 'a' )
        return CYAN;
    if( tag[0] == 'w' && tag[1] == 'h' && tag[2] == 'i' )
        return WHITE;
    if( tag[0] == 'y' && tag[1] == 'e' && tag[2] == 'l' )
        return YELLOW;
    if( tag[0] == 'r' && tag[1] == 'e' && tag[2] == 'd' )
        return RED;
    if( tag[0] == 'g' && tag[1] == 'r' && tag[2] == 'e' )
        return GREEN;
    if( tag[0] == 'b' && tag[1] == 'l' && tag[2] == 'u' )
        return BLUE;
    if( tag[0] == 'm' && tag[1] == 'a' && tag[2] == 'g' )
        return MAGENTA;
    if( tag[0] == 'b' && tag[1] == 'l' && tag[2] == 'a' )
        return BLACK;
    if( tag[0] == 'l' && tag[1] == 'r' && tag[2] == 'e' )
        return LIGHTRED;
    if( tag[0] == 'd' && tag[1] == 'r' && tag[2] == 'e' )
        return DARKRED;
    if( tag[0] == 'd' && tag[1] == 'b' && tag[2] == 'l' )
        return DARKBLUE;
    if( tag[0] == 'o' && tag[1] == 'r' && tag[2] == '1' )
        return ORANGE1;
    if( tag[0] == 'o' && tag[1] == 'r' && tag[2] == '2' )
        return ORANGE2;
    if( tag[0] == 'o' && tag[1] == 'r' && tag[2] == '3' )
        return ORANGE3;
    if( tag[0] == 'g' && tag[1] == 'r' && tag[2] == '1' )
        return GREEN1;
    if( tag[0] == 'g' && tag[1] == 'r' && tag[2] == '2' )
        return GREEN2;
    if( tag[0] == 'g' && tag[1] == 'r' && tag[2] == '3' )
        return GREEN3;
    return -1;
}

static bool
font_is_hex_digit(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int
font_parse_hex_rgb(char const* hex, int len)
{
    if( (len != 6 && len != 8) )
        return -1;
    assert(hex);

    int rgb = 0;
    for( int i = 0; i < 6; i++ )
    {
        if( !font_is_hex_digit(hex[i]) )
            return -1;
        int v;
        char const c = hex[i];
        if( c >= '0' && c <= '9' )
            v = c - '0';
        else if( c >= 'a' && c <= 'f' )
            v = c - 'a' + 10;
        else
            v = c - 'A' + 10;
        rgb = (rgb << 4) | v;
    }

    if( len == 8 )
    {
        for( int i = 6; i < 8; i++ )
        {
            if( !font_is_hex_digit(hex[i]) )
                return -1;
        }
    }

    return rgb;
}

int
ToriDraw_FontParseHexColor(char const* hex, int len)
{
    return font_parse_hex_rgb(hex, len);
}

static bool
font_char_eq_icase(
    char a,
    char b)
{
    if( a >= 'A' && a <= 'Z' )
        a = (char)(a + ('a' - 'A'));
    if( b >= 'A' && b <= 'Z' )
        b = (char)(b + ('a' - 'A'));
    return a == b;
}

static bool
font_match_icase_literal(
    char const* p,
    char const* lit,
    int lit_len)
{
    for( int k = 0; k < lit_len; k++ )
    {
        if( !font_char_eq_icase(p[k], lit[k]) )
            return false;
    }
    return true;
}

/**
 * The style the markup tags mutate as a string is walked (struct
 * ToriDraw_FontStyle): glyph colour plus the two rule colours. One struct
 * because the tokens that set them share a grammar, so every walk that needs
 * one of them has to skip all of them — a walk that knows `<col=…>` but not
 * `<str>` prints the tag it does not know as literal text.
 */
static struct ToriDraw_FontStyle
font_markup_style_init(int default_color)
{
    struct ToriDraw_FontStyle style;
    style.color = default_color;
    style.underline = -1;
    style.strike = -1;
    return style;
}

/* The deob's own number parser (Statics.method2551): an optional sign, then
 * at least one digit of `radix`, and nothing else. Overflow is a failure. */
static bool
font_parse_radix(
    char const* s,
    int n,
    int radix,
    int* out)
{
    long long v = 0;
    bool negative = false;
    bool any = false;

    for( int k = 0; k < n; k++ )
    {
        int const c = (unsigned char)s[k];
        int d;

        if( k == 0 && c == '-' )
        {
            negative = true;
            continue;
        }
        if( k == 0 && c == '+' )
            continue;
        if( c >= '0' && c <= '9' )
            d = c - '0';
        else if( c >= 'A' && c <= 'Z' )
            d = c - 'A' + 10;
        else if( c >= 'a' && c <= 'z' )
            d = c - 'a' + 10;
        else
            return false;
        if( d >= radix )
            return false;
        v = v * radix + (negative ? -d : d);
        if( v > INT32_MAX || v < INT32_MIN )
            return false;
        any = true;
    }
    if( !any )
        return false;
    *out = (int)v;
    return true;
}

static bool
font_tag_is(
    char const* tag,
    int n,
    char const* name)
{
    int const k = (int)strlen(name);
    return n == k && strncmp(tag, name, (size_t)k) == 0;
}

static bool
font_tag_value(
    char const* tag,
    int n,
    char const* prefix,
    int* out)
{
    int const k = (int)strlen(prefix);
    return n > k && strncmp(tag, prefix, (size_t)k) == 0 && font_parse_radix(tag + k, n - k, 16, out);
}

/*
 * `<img=N>`: the mod icons, one table for every font (deob Statics.field7115).
 * A tag naming one draws it in the line -- bottom on the baseline, its width
 * advancing the pen (class671: `y + ascent - height`, `x += width`) -- and a
 * tag naming none draws nothing and takes no room. The client fills the table
 * once its mod_icons sprites are resident (ToriDraw_FontSetIcons).
 */
static int
font_try_consume_markup(
    char const* text,
    int len,
    int i,
    int default_color,
    struct ToriDraw_FontStyle* style,
    unsigned char* emit_char_out);

static struct ToriDraw_FontIcon* s_font_icons;
static int s_font_icon_count;

void
ToriDraw_FontSetIcons(
    struct ToriDraw_FontIcon const* icons,
    int count)
{
    assert(count >= 0);
    assert(count == 0 || icons);
    TORIDRAW_FREE(s_font_icons);
    s_font_icons = NULL;
    s_font_icon_count = 0;
    if( count == 0 )
        return;
    s_font_icons = TORIDRAW_MALLOC((size_t)count * sizeof(*s_font_icons));
    assert(s_font_icons);
    memcpy(s_font_icons, icons, (size_t)count * sizeof(*s_font_icons));
    s_font_icon_count = count;
}

struct ToriDraw_FontIcon const*
ToriDraw_FontIconAt(int index)
{
    if( index < 0 || index >= s_font_icon_count )
        return NULL;
    return &s_font_icons[index];
}

/* The icon a `consumed`-byte token at text[i] names, or -1. */
static int
font_markup_icon(
    char const* text,
    int i,
    int consumed)
{
    int value;

    if( consumed < 3 || text[i] != '<' || text[i + consumed - 1] != '>' )
        return -1;
    if( consumed - 2 <= 4 || strncmp(&text[i + 1], "img=", 4) != 0 )
        return -1;
    if( !font_parse_radix(&text[i + 5], consumed - 6, 10, &value) )
        return -1;
    return ToriDraw_FontIconAt(value) ? value : -1;
}

static int
font_markup_icon_advance(
    char const* text,
    int i,
    int consumed)
{
    int const icon = font_markup_icon(text, i, consumed);
    return icon >= 0 ? s_font_icons[icon].width : 0;
}

int
ToriDraw_FontMarkupIconAdvance(
    char const* text,
    int len,
    int index)
{
    int const consumed = font_try_consume_markup(text, len, index, 0, NULL, NULL);
    return consumed > 0 ? font_markup_icon_advance(text, index, consumed) : 0;
}

/*
 * What a tag does to the style (deob class671 method14556). A value that does
 * not parse leaves the style as it was; a tag nothing here knows -- `<img=…>`,
 * `<shad>`, a typo -- changes nothing. Either way the caller has already
 * swallowed it.
 */
static void
font_apply_tag(
    char const* tag,
    int n,
    int default_color,
    struct ToriDraw_FontStyle* style)
{
    int v;

    if( font_tag_value(tag, n, "col=", &v) )
        style->color = v & 0xffffff;
    else if( font_tag_is(tag, n, "/col") )
        style->color = default_color;
    else if( font_tag_value(tag, n, "str=", &v) )
        style->strike = v & 0xffffff;
    else if( font_tag_is(tag, n, "str") )
        style->strike = TORIDRAW_FONT_STRIKE_DEFAULT_RGB;
    else if( font_tag_is(tag, n, "/str") )
        style->strike = -1;
    else if( font_tag_value(tag, n, "u=", &v) )
        style->underline = v & 0xffffff;
    else if( font_tag_is(tag, n, "u") )
        style->underline = 0;
    else if( font_tag_is(tag, n, "/u") )
        style->underline = -1;
    else if( font_tag_is(tag, n, "br") )
        *style = font_markup_style_init(default_color);
}

/*
 * `@key@` macros (deob class202.field2713: CS2 translations_set fills it,
 * translations_clear empties it). The draw loops replace `@key@` -- a key of
 * letters, digits and '_' -- with the key's value, nothing when it has none
 * (class11 method224), and the measuring walks skip the token outright
 * (class11 method187): the values are markup, `q_mes` is `<col=0ab0ff>`, so a
 * token takes no width and only its tags reach the style. The server sends
 * the key, not the colour: "you've completed a quest: @q_mes@Imp Catcher".
 *
 * With no table -- the 2004 clients, or before the CS2 that fills it has run --
 * the grammar is theirs: any five bytes `@xyz@`, the colour of that name if it
 * is one (`@red@`), and every other `@` is text. Once a table exists a key
 * with no entry still falls back to that colour.
 */
struct FontTranslation
{
    char* key; /* lower-cased */
    char* value;
};

static struct FontTranslation* s_font_translations;
static int s_font_translation_count;
static int s_font_translation_cap;

static char*
font_strdup(char const* s)
{
    size_t const n = strlen(s) + 1;
    char* const copy = TORIDRAW_MALLOC(n);
    assert(copy);
    memcpy(copy, s, n);
    return copy;
}

/* The entry for the `n`-byte `key`, any case, or NULL. */
static struct FontTranslation*
font_translation_find(
    char const* key,
    int n)
{
    for( int t = 0; t < s_font_translation_count; t++ )
    {
        struct FontTranslation* const entry = &s_font_translations[t];
        if( (int)strlen(entry->key) == n && font_match_icase_literal(key, entry->key, n) )
            return entry;
    }
    return NULL;
}

void
ToriDraw_FontSetTranslation(
    char const* key,
    char const* value)
{
    assert(key);
    assert(value);
    int const n = (int)strlen(key);
    struct FontTranslation* entry = font_translation_find(key, n);
    if( entry )
    {
        char* const copy = font_strdup(value);
        TORIDRAW_FREE(entry->value);
        entry->value = copy;
        return;
    }
    if( s_font_translation_count == s_font_translation_cap )
    {
        int const cap = s_font_translation_cap ? s_font_translation_cap * 2 : 64;
        void* const grown =
            TORIDRAW_REALLOC(s_font_translations, (size_t)cap * sizeof(*s_font_translations));
        assert(grown);
        s_font_translations = grown;
        s_font_translation_cap = cap;
    }
    entry = &s_font_translations[s_font_translation_count++];
    entry->key = font_strdup(key);
    entry->value = font_strdup(value);
    for( char* c = entry->key; *c; c++ )
    {
        if( *c >= 'A' && *c <= 'Z' )
            *c = (char)(*c + ('a' - 'A'));
    }
}

void
ToriDraw_FontClearTranslations(void)
{
    for( int t = 0; t < s_font_translation_count; t++ )
    {
        TORIDRAW_FREE(s_font_translations[t].key);
        TORIDRAW_FREE(s_font_translations[t].value);
    }
    TORIDRAW_FREE(s_font_translations);
    s_font_translations = NULL;
    s_font_translation_count = 0;
    s_font_translation_cap = 0;
}

/* Statics.method580: a key is one or more of [A-Za-z0-9_]. */
static bool
font_is_macro_key_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/* Bytes of the `@key@` token at text[i], or 0 when there is none there. */
static int
font_macro_length(
    char const* text,
    int len,
    int i)
{
    int j = i + 1;

    if( text[i] != '@' )
        return 0;
    if( s_font_translation_count == 0 )
        return i + 4 < len && text[i + 4] == '@' ? 5 : 0;
    while( j < len && text[j] != '@' )
    {
        if( !font_is_macro_key_char(text[j]) )
            return 0;
        j++;
    }
    if( j >= len || j == i + 1 )
        return 0;
    return j - i + 1;
}

/* What `@key@` does to the style: its value's tags, in order. A key with no
 * value is the 2004 colour of that name, if it is one. */
static void
font_apply_macro(
    char const* key,
    int n,
    int default_color,
    struct ToriDraw_FontStyle* style)
{
    struct FontTranslation const* const entry = font_translation_find(key, n);

    if( entry )
    {
        int const value_len = (int)strlen(entry->value);
        for( int k = 0; k < value_len; )
        {
            int const consumed = entry->value[k] == '<'
                                     ? font_try_consume_markup(entry->value, value_len, k, default_color, style, NULL)
                                     : 0;
            k += consumed > 0 ? consumed : 1;
        }
        return;
    }
    if( n == 3 )
    {
        int const tagged = ToriDraw_FontEvaluateColorTag(key);
        if( tagged >= 0 )
            style->color = tagged;
    }
}

/**
 * `style` is optional: pass NULL to only measure the token grammar (how many
 * bytes the token spans and what character it renders), which is what the
 * measuring and wrapping walks want.
 */
static int
font_try_consume_markup(
    char const* text,
    int len,
    int i,
    int default_color,
    struct ToriDraw_FontStyle* style,
    unsigned char* emit_char_out)
{
    if( i < 0 || i >= len )
        return 0;
    assert(text);

    if( emit_char_out )
        *emit_char_out = 0;

    int const macro = font_macro_length(text, len, i);
    if( macro > 0 )
    {
        if( style )
            font_apply_macro(&text[i + 1], macro - 2, default_color, style);
        return macro;
    }

    /* `<at>` is the '@' a string escapes so it is not read as a macro
     * (class11 method235 writes it, the draw loop reads it back). */
    if( text[i] == '<' && len - i >= 4 &&
        font_match_icase_literal(&text[i + 1], "at>", 3) )
    {
        if( emit_char_out )
            *emit_char_out = '@';
        return 4;
    }

    if( text[i] == '<' && len - i >= 4 &&
        font_match_icase_literal(&text[i + 1], "gt>", 3) )
    {
        if( emit_char_out )
            *emit_char_out = '>';
        return 4;
    }

    if( text[i] == '<' && len - i >= 4 &&
        font_match_icase_literal(&text[i + 1], "lt>", 3) )
    {
        if( emit_char_out )
            *emit_char_out = '<';
        return 4;
    }

    /*
     * Every other `<` opens a tag, whatever it says (deob class671's draw
     * loop): the text up to the next `>` is the tag, and none of it is drawn.
     * What the tag MEANS is decided after that, and a tag that means nothing
     * -- an unknown name, or a value that does not parse, such as the
     * `<col=0xff0000>` some interfaces build -- is still swallowed whole, never
     * printed. A second `<` before the `>` restarts the tag there, and a `<`
     * that is never closed swallows the rest of the line.
     */
    if( text[i] == '<' )
    {
        int j = i + 1;

        while( j < len && text[j] != '>' && text[j] != '<' )
            j++;
        if( j >= len )
            return len - i;
        if( text[j] == '<' )
            return j - i;
        if( style )
            font_apply_tag(&text[i + 1], j - i - 1, default_color, style);
        return j - i + 1;
    }

    return 0;
}

int
ToriDraw_FontMarkupTokenLength(
    char const* text,
    int len,
    int index,
    unsigned char* emit_char_out)
{
    return font_try_consume_markup(text, len, index, 0, NULL, emit_char_out);
}

static int
font_space_advance(struct ToriDraw_Font const* font)
{
    int const adv = font->advance[TORIDRAW_FONT_ADVANCE_ONLY_GLYPH];
    return adv > 0 ? adv : 4;
}

static bool
font_is_rs_space_char(unsigned char ch)
{
    /* The space alone. '|' is a printable glyph in this font family -- it is
     * the caret both references draw on the login screen ("@yel@|") -- and
     * calling it a space made that caret invisible. */
    return ch == ' ';
}

static int
font_glyph_advance(
    struct ToriDraw_Font const* font,
    int gi)
{
    int adv = font->advance[gi];
    return adv > 0 ? adv : 4;
}

void
ToriDraw_FontInitCharcodeset(struct ToriDraw_Font* font)
{
    font_init_charcodeset(font);
}

void
ToriDraw_FontFree(struct ToriDraw_Font* font)
{
    if( !font )
        return;
    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        TORIDRAW_FREE(font->glyph_alpha[i]);
        font->glyph_alpha[i] = NULL;
    }
    TORIDRAW_FREE(font);
}

bool
ToriDraw_FontValidate(struct ToriDraw_Font* font)
{
    assert(font);

    for( int i = 0; i < 256; i++ )
    {
        int const gi = (unsigned char)font->charcodeset[i];
        if( gi > TORIDRAW_FONT_ADVANCE_ONLY_GLYPH )
            return false;
    }

    bool has_drawable_glyph = false;
    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        int const gw = font->glyph_width[i];
        int const gh = font->glyph_height[i];
        if( gw < 0 || gh < 0 )
            return false;
        if( gw > 0 && gh > 0 )
        {
            if( !font->glyph_alpha[i] )
                return false;
            has_drawable_glyph = true;
        }
    }
    return has_drawable_glyph;
}

static int
font_glyph_index(
    struct ToriDraw_Font const* font,
    unsigned char ch)
{
    if( font_is_rs_space_char(ch) )
        return TORIDRAW_FONT_ADVANCE_ONLY_GLYPH;

    int gi = (unsigned char)font->charcodeset[ch];
    if( gi >= 0 && gi <= TORIDRAW_FONT_ADVANCE_ONLY_GLYPH )
        return gi;

    gi = (unsigned char)font->charcodeset[(unsigned char)' '];
    if( gi >= 0 && gi <= TORIDRAW_FONT_ADVANCE_ONLY_GLYPH )
        return gi;

    assert(!"invalid font charcodeset");
    return TORIDRAW_FONT_ADVANCE_ONLY_GLYPH;
}

static bool
font_glyph_drawable(
    struct ToriDraw_Font const* font,
    int gi)
{
    assert(font);
    assert(gi >= 0);
    assert(gi <= TORIDRAW_FONT_ADVANCE_ONLY_GLYPH);

    /* The advance-only glyph is a legitimate answer from font_glyph_index --
     * a space, or any character this font's charcodeset does not map (an
     * NBSP out of a chat line) -- and it indexes one past every glyph array.
     * It moves the pen and draws nothing. */
    if( gi == TORIDRAW_FONT_ADVANCE_ONLY_GLYPH )
        return false;

    int const gw = font->glyph_width[gi];
    int const gh = font->glyph_height[gi];
    if( gw <= 0 || gh <= 0 )
        return false;
    if( !font->glyph_alpha[gi] )
        return false;
    return true;
}

static bool
font_line_break_at(
    char const* p,
    int* advance_out)
{
    assert(p);
    if( p[0] == '\0' )
        return false;

    if( p[0] == '\\' && p[1] == 'n' )
    {
        *advance_out = 2;
        return true;
    }

    if( p[0] == '\r' && p[1] == '\n' )
    {
        *advance_out = 2;
        return true;
    }

    if( p[0] == '\n' || p[0] == '\r' )
    {
        *advance_out = 1;
        return true;
    }

    if( p[0] == '<' && font_char_eq_icase(p[1], 'b') && font_char_eq_icase(p[2], 'r') &&
        p[3] == '/' && font_char_eq_icase(p[4], '>') )
    {
        *advance_out = 5;
        return true;
    }

    if( p[0] == '<' && font_char_eq_icase(p[1], 'b') && font_char_eq_icase(p[2], 'r') &&
        p[3] == '>' )
    {
        *advance_out = 4;
        return true;
    }

    return false;
}

static char const*
font_next_line(
    char const* rest,
    int* line_len_out,
    int* break_advance_out)
{
    char const* p = rest;
    while( p[0] != '\0' )
    {
        if( font_line_break_at(p, break_advance_out) )
        {
            *line_len_out = (int)(p - rest);
            return p;
        }
        p++;
    }

    *line_len_out = (int)(p - rest);
    *break_advance_out = 0;
    return p;
}

/*
 * `markup` false is plain text (ToriDraw_FontMeasurePlain and the other
 * *Plain entry points): every byte is its own glyph -- `<`, `>`, `@` and what
 * follows them included -- so a string measures and draws as it was typed.
 */
static int
font_measure_range_mode(
    struct ToriDraw_Font* font,
    char const* text,
    int len,
    bool markup)
{
    assert(font && text && len > 0);

    int width = 0;
    int const space_adv = font_space_advance(font);

    for( int i = 0; i < len; i++ )
    {
        unsigned char emit_char = 0;
        int const consumed =
            markup ? font_try_consume_markup(text, len, i, 0, NULL, &emit_char) : 0;
        if( consumed > 0 )
        {
            if( emit_char )
            {
                int const gi = font_glyph_index(font, emit_char);
                width += font_glyph_advance(font, gi);
            }
            width += font_markup_icon_advance(text, i, consumed);
            i += consumed - 1;
            continue;
        }
        if( font_is_rs_space_char((unsigned char)text[i]) )
        {
            width += space_adv;
            continue;
        }
        int const gi = font_glyph_index(font, (unsigned char)text[i]);
        width += font_glyph_advance(font, gi);
    }
    return width;
}

static int
font_measure_range(
    struct ToriDraw_Font* font,
    char const* text,
    int len)
{
    return font_measure_range_mode(font, text, len, true);
}

int
ToriDraw2D_MeasureString(
    struct ToriDraw_Font* font,
    char const* text)
{
    assert(font && text);

    int max_width = 0;
    char const* rest = text;

    for( ;; )
    {
        int line_len = 0;
        int break_advance = 0;
        font_next_line(rest, &line_len, &break_advance);

        /* An empty line (an empty string, a leading or doubled `<br>`) is
         * zero wide; the range walker takes only a non-empty range. */
        int const line_width = line_len > 0 ? font_measure_range(font, rest, line_len) : 0;
        if( line_width > max_width )
            max_width = line_width;

        if( break_advance == 0 )
            break;

        rest += line_len + break_advance;
    }

    return max_width;
}

static int
font_wrap_segment_max_width(
    struct ToriDraw_Font* font,
    char const* text,
    int len,
    int max_width)
{
    assert(font);
    assert(text);
    if( len <= 0 )
        return 0;
    if( max_width <= 0 )
        return font_measure_range(font, text, len);

    int max_line = 0;
    int cur_w = 0;
    int word_start = 0;
    int const space_adv = font_space_advance(font);

    for( int i = 0; i <= len; i++ )
    {
        if( i < len && text[i] != ' ' )
            continue;

        int const word_len = i - word_start;
        int const word_w =
            word_len > 0 ? font_measure_range(font, text + word_start, word_len) : 0;

        if( word_len == 0 )
        {
            word_start = i + 1;
            continue;
        }

        int const candidate = cur_w == 0 ? word_w : (cur_w + space_adv + word_w);
        if( cur_w > 0 && candidate > max_width )
        {
            if( cur_w > max_line )
                max_line = cur_w;
            cur_w = word_w;
        }
        else
            cur_w = candidate;

        word_start = i + 1;
    }

    if( cur_w > max_line )
        max_line = cur_w;
    return max_line;
}

int
ToriDraw2D_WrapMaxLineWidth(
    struct ToriDraw_Font* font,
    char const* text,
    int max_width)
{
    assert(font && text);

    if( text[0] == '\0' )
        return 0;

    int max_line = 0;
    char const* rest = text;

    for( ;; )
    {
        int line_len = 0;
        int break_advance = 0;
        font_next_line(rest, &line_len, &break_advance);

        if( line_len > 0 )
        {
            int const w = font_wrap_segment_max_width(font, rest, line_len, max_width);
            if( w > max_line )
                max_line = w;
        }

        if( break_advance == 0 )
            break;

        rest += line_len + break_advance;
    }

    return max_line;
}

static int
font_wrap_segment_line_count(
    struct ToriDraw_Font* font,
    char const* text,
    int len,
    int max_width)
{
    assert(font);
    assert(text);
    if( len <= 0 )
        return 0;

    if( max_width <= 0 )
        return 1;

    int lines = 1;
    int cur_w = 0;
    int word_start = 0;

    for( int i = 0; i <= len; i++ )
    {
        bool const at_end = i == len;
        bool const is_space = !at_end && text[i] == ' ';
        if( !at_end && !is_space )
            continue;

        int const word_len = i - word_start;
        if( word_len <= 0 )
        {
            word_start = i + 1;
            continue;
        }

        int word_w = font_measure_range(font, text + word_start, word_len);
        int space_adv = 0;
        if( !at_end && is_space )
            space_adv = font->glyph_width[(unsigned char)' '];

        int const candidate = cur_w == 0 ? word_w : (cur_w + space_adv + word_w);
        if( cur_w > 0 && candidate > max_width )
        {
            lines++;
            cur_w = word_w;
        }
        else
            cur_w = candidate;

        word_start = i + 1;
    }

    return lines > 0 ? lines : 1;
}

int
ToriDraw2D_WrapLineCount(
    struct ToriDraw_Font* font,
    char const* text,
    int max_width)
{
    assert(font && text);

    if( text[0] == '\0' )
        return 0;

    int total = 0;
    char const* rest = text;

    for( ;; )
    {
        int line_len = 0;
        int break_advance = 0;
        font_next_line(rest, &line_len, &break_advance);

        if( line_len > 0 )
            total += font_wrap_segment_line_count(font, rest, line_len, max_width);
        else
            total += 1;

        if( break_advance == 0 )
            break;

        rest += line_len + break_advance;
    }

    return total > 0 ? total : 1;
}

/*
 * The output scale: layout -> buffer, per axis, as buf/layout. Identity (the
 * zero value) writes 1:1. Thread-local because a scale is one caller's
 * frame state, and a renderer on another thread must not inherit it.
 * @see ToriDraw2D_FontSetOutputScale.
 */
static _Thread_local struct
{
    int on;
    int buf_w, layout_w;
    int buf_h, layout_h;
} g_font_scale;

void
ToriDraw2D_FontSetOutputScale(int buf_w, int layout_w, int buf_h, int layout_h)
{
    assert(buf_w > 0);
    assert(layout_w > 0);
    assert(buf_h > 0);
    assert(layout_h > 0);
    g_font_scale.on = buf_w != layout_w || buf_h != layout_h;
    g_font_scale.buf_w = buf_w;
    g_font_scale.layout_w = layout_w;
    g_font_scale.buf_h = buf_h;
    g_font_scale.layout_h = layout_h;
}

/* floor(v * num / den) for a positive den, negative v included. */
static inline int
font_scale_floor(int v, int num, int den)
{
    long long const n = (long long)v * num;
    long long q = n / den;
    if( (n % den != 0) && (n < 0) )
        q--;
    return (int)q;
}

/* The layout pixel a buffer pixel belongs to: the largest v whose mapped
 * edge floor(v * buf / layout) is at or before p. NOT floor(p * layout / buf)
 * -- that hands the first buffer pixel of every layout pixel to its left
 * neighbour, and a layout pixel one buffer pixel wide vanishes (letters lost
 * a stroke at 133%). p is never negative here: it is inside the clip. */
static inline int
font_scale_owner(int p, int buf, int layout)
{
    return (int)(((long long)(p + 1) * layout + buf - 1) / buf) - 1;
}

/* One glyph pixel over `dst`: solid where the byte is 255 -- every byte of a
 * mask, so a cache face draws exactly as it always did -- and blended by it
 * where it is coverage (a chrome face rasterised at a fractional scale puts
 * 64, 128 or 191 on the one-row edges between its whole-pixel stems). */
static inline toripixel_t
font_glyph_pixel(toripixel_t dst, uint8_t alpha, int color)
{
    toripixel_t const ink = toripixel_pack_argb8888((uint32_t)color);
    if( alpha == 0xFF )
        return ink;
    return alpha_blend((int)alpha, dst, ink);
}

/* One layout-space glyph written into a scaled buffer: every buffer pixel
 * inside the glyph's mapped box samples the texel it came from. The clip is
 * already in buffer pixels. */
static int
font_draw_glyph_pixels_scaled(
    struct ToriDraw_Font const* font,
    int gi,
    int gx,
    int gy,
    int color,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer)
{
    int const gw = font->glyph_width[gi];
    int const gh = font->glyph_height[gi];
    int const bw = g_font_scale.buf_w;
    int const lw = g_font_scale.layout_w;
    int const bh = g_font_scale.buf_h;
    int const lh = g_font_scale.layout_h;
    int x0 = font_scale_floor(gx, bw, lw);
    int x1 = font_scale_floor(gx + gw, bw, lw);
    int y0 = font_scale_floor(gy, bh, lh);
    int y1 = font_scale_floor(gy + gh, bh, lh);
    int pixels_written = 0;

    if( x0 < cl )
        x0 = cl;
    if( x1 > cr )
        x1 = cr;
    if( y0 < ct )
        y0 = ct;
    if( y1 > cb )
        y1 = cb;
    if( x0 >= x1 || y0 >= y1 )
        return 0;

    /* Walked edge to edge: one divide per texel crossed, not two per pixel --
     * chat is thousands of glyphs a frame. */
    int row = font_scale_owner(y0, bh, lh) - gy;
    int row_edge = font_scale_floor(gy + row + 1, bh, lh);
    int const col_first = font_scale_owner(x0, bw, lw) - gx;
    int const col_first_edge = font_scale_floor(gx + col_first + 1, bw, lw);
    for( int y = y0; y < y1; y++ )
    {
        while( y >= row_edge )
        {
            row++;
            row_edge = font_scale_floor(gy + row + 1, bh, lh);
        }
        int const r = row < 0 ? 0 : (row >= gh ? gh - 1 : row);
        uint8_t const* arow = font->glyph_alpha[gi] + (size_t)r * gw;
        toripixel_t* drow = pixel_buffer + (size_t)y * stride;
        int col = col_first;
        int col_edge = col_first_edge;
        for( int x = x0; x < x1; x++ )
        {
            while( x >= col_edge )
            {
                col++;
                col_edge = font_scale_floor(gx + col + 1, bw, lw);
            }
            int const c = col < 0 ? 0 : (col >= gw ? gw - 1 : col);
            if( arow[c] == 0 )
                continue;
            drow[x] = font_glyph_pixel(drow[x], arow[c], color);
            pixels_written++;
        }
    }
    return pixels_written;
}

static int
font_draw_glyph_pixels(
    struct ToriDraw_Font const* font,
    int gi,
    int gx,
    int gy,
    int color,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer)
{
    if( !font_glyph_drawable(font, gi) )
        return 0;
    if( g_font_scale.on )
        return font_draw_glyph_pixels_scaled(
            font, gi, gx, gy, color, cl, ct, cr, cb, stride, pixel_buffer);

    int pixels_written = 0;
    int const gw = font->glyph_width[gi];
    int const gh = font->glyph_height[gi];

    /* Clamp the glyph's row/column range once. Glyphs are 5-12 px wide and
     * text is drawn thousands of times a frame, so the two clip compares this
     * removes from every pixel were a large share of the per-glyph work. */
    int col_begin = 0;
    int col_stop = gw;
    if( gx < cl )
        col_begin = cl - gx;
    if( gx + col_stop > cr )
        col_stop = cr - gx;

    int row_begin = 0;
    int row_stop = gh;
    if( gy < ct )
        row_begin = ct - gy;
    if( gy + row_stop > cb )
        row_stop = cb - gy;

    if( col_begin >= col_stop || row_begin >= row_stop )
        return 0;

    for( int row = row_begin; row < row_stop; row++ )
    {
        uint8_t const* arow = font->glyph_alpha[gi] + (size_t)row * gw;
        toripixel_t* drow = pixel_buffer + (size_t)(gy + row) * stride + gx;

        for( int col = col_begin; col < col_stop; col++ )
        {
            if( arow[col] == 0 )
                continue;
            drow[col] = font_glyph_pixel(drow[col], arow[col], color);
            pixels_written++;
        }
    }
    return pixels_written;
}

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

void
ToriDraw_FontVisitGlyphs(
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int default_color_rgb,
    ToriDraw_FontGlyphCallback callback,
    void* ctx)
{
    ToriDraw_FontVisitGlyphsStyled(font, text, x, y, default_color_rgb, false, callback, ctx);
}

static void
font_visit_glyphs_range(
    struct ToriDraw_Font* font,
    char const* text,
    int len,
    int x,
    int y,
    int default_color_rgb,
    struct ToriDraw_FontStyle style,
    ToriDraw_FontGlyphCallback callback,
    ToriDraw_FontIconCallback icon_callback,
    void* ctx,
    bool markup)
{
    assert(font && text && len > 0 && callback);

    /* Glyph callbacks draw glyphs only, so the rule colours this collects are
     * unused here — the renderers that want rules stroke them separately. */
    int const space_adv = font_space_advance(font);

    for( int i = 0; i < len; i++ )
    {
        unsigned char emit_char = 0;
        int const consumed =
            markup ? font_try_consume_markup(text, len, i, default_color_rgb, &style, &emit_char) : 0;
        if( consumed > 0 )
        {
            if( emit_char )
            {
                int const gi = font_glyph_index(font, emit_char);
                if( font_glyph_drawable(font, gi) )
                {
                    int const gx = x + font->offset_x[gi];
                    int const gy = y + font->offset_y[gi];
                    callback(ctx, font, gi, gx, gy, style.color);
                }
                x += font_glyph_advance(font, gi);
            }
            {
                int const icon = font_markup_icon(text, i, consumed);
                if( icon >= 0 )
                {
                    int const top = y + font->line_height - s_font_icons[icon].height;
                    if( icon_callback )
                        icon_callback(ctx, &s_font_icons[icon], x, top);
                    x += s_font_icons[icon].width;
                }
            }
            i += consumed - 1;
            continue;
        }
        if( font_is_rs_space_char((unsigned char)text[i]) )
        {
            x += space_adv;
            continue;
        }

        int const gi = font_glyph_index(font, (unsigned char)text[i]);
        if( font_glyph_drawable(font, gi) )
        {
            int const gx = x + font->offset_x[gi];
            int const gy = y + font->offset_y[gi];
            callback(ctx, font, gi, gx, gy, style.color);
        }
        x += font_glyph_advance(font, gi);
    }
}

void
ToriDraw_FontVisitGlyphsStyled(
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int default_color_rgb,
    bool center,
    ToriDraw_FontGlyphCallback callback,
    void* ctx)
{
    ToriDraw_FontVisitGlyphsStyledIcons(
        font, text, x, y, default_color_rgb, center, callback, NULL, ctx);
}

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
    void* ctx)
{
    assert(font && text && callback);

    int const line_step = font->line_height > 0 ? font->line_height : 1;
    char const* rest = text;

    for( ;; )
    {
        int line_len = 0;
        int break_advance = 0;
        char const* break_at = font_next_line(rest, &line_len, &break_advance);

        int line_x = x;
        if( center && line_len > 0 )
            line_x -= font_measure_range(font, rest, line_len) / 2;

        if( line_len > 0 )
            font_visit_glyphs_range(
                font,
                rest,
                line_len,
                line_x,
                y,
                default_color_rgb,
                font_markup_style_init(default_color_rgb),
                callback,
                icon_callback,
                ctx,
                true);

        if( break_advance == 0 )
            break;

        y += line_step;
        rest = break_at + break_advance;
    }
}

void
ToriDraw_FontVisitBoxLine(
    struct ToriDraw_Font* font,
    struct ToriDraw_FontBoxLine const* line,
    int dx,
    int dy,
    int color,
    ToriDraw_FontGlyphCallback callback,
    ToriDraw_FontIconCallback icon_callback,
    void* ctx)
{
    assert(font);
    assert(line);
    assert(callback);
    if( line->len <= 0 )
        return;
    font_visit_glyphs_range(
        font,
        line->text,
        line->len,
        line->x + dx,
        line->y + dy,
        color,
        line->style,
        callback,
        icon_callback,
        ctx,
        true);
}

static void
font_draw_mask(
    int w,
    int h,
    uint8_t const* src,
    int src_off,
    int src_step,
    toripixel_t* dst,
    int dst_off,
    int dst_step,
    int rgb)
{
    int hw = -(w >> 2);
    w = -(w & 0x3);
    for( int y = -h; y < 0; y++ )
    {
        for( int x = hw; x < 0; x++ )
        {
            if( src[src_off++] == 0 )
                dst_off++;
            else
                dst[dst_off++] = rgb;

            if( src[src_off++] == 0 )
                dst_off++;
            else
                dst[dst_off++] = rgb;

            if( src[src_off++] == 0 )
                dst_off++;
            else
                dst[dst_off++] = rgb;

            if( src[src_off++] == 0 )
                dst_off++;
            else
                dst[dst_off++] = rgb;
        }
        for( int x = w; x < 0; x++ )
        {
            if( src[src_off++] == 0 )
                dst_off++;
            else
                dst[dst_off++] = rgb;
        }
        src_off += src_step;
        dst_off += dst_step;
    }
}

/** One-pixel horizontal rule under (underline) or through (strike) one advance. */
static void
font_draw_rule_span(
    int x,
    int y,
    int width,
    int rgb,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer)
{
    if( width <= 0 )
        return;
    assert(pixel_buffer);
    int y0 = y;
    int y1 = y + 1;
    int x0 = x;
    int x1 = x + width;
    if( g_font_scale.on )
    {
        /* One layout row: as many buffer rows as it covers. */
        x0 = font_scale_floor(x, g_font_scale.buf_w, g_font_scale.layout_w);
        x1 = font_scale_floor(x + width, g_font_scale.buf_w, g_font_scale.layout_w);
        y0 = font_scale_floor(y, g_font_scale.buf_h, g_font_scale.layout_h);
        y1 = font_scale_floor(y + 1, g_font_scale.buf_h, g_font_scale.layout_h);
    }
    if( y0 < ct )
        y0 = ct;
    if( y1 > cb )
        y1 = cb;
    if( x0 < cl )
        x0 = cl;
    if( x1 > cr )
        x1 = cr;
    if( x0 >= x1 || y0 >= y1 )
        return;
    int const argb = (int)(0xFF000000u | (uint32_t)(rgb & 0xFFFFFF));
    for( int py = y0; py < y1; py++ )
    {
        toripixel_t* row = pixel_buffer + py * stride;
        for( int px = x0; px < x1; px++ )
            row[px] = toripixel_pack_argb8888((uint32_t)argb);
    }
}

/** Both rules for one advance — they are independent and can be on together. */
static void
font_draw_style_rules(
    struct ToriDraw_FontStyle const* style,
    int x,
    int advance,
    int underline_y,
    int strike_y,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer)
{
    if( style->strike >= 0 )
        font_draw_rule_span(
            x, strike_y, advance, style->strike, cl, ct, cr, cb, stride, pixel_buffer);
    if( style->underline >= 0 )
        font_draw_rule_span(
            x, underline_y, advance, style->underline, cl, ct, cr, cb, stride, pixel_buffer);
}

/* The same into a scaled buffer, as the letters beside it: every buffer pixel
 * samples the texel it came from. The clip is in buffer pixels. */
static int
font_draw_icon_pixels_scaled(
    struct ToriDraw_FontIcon const* icon,
    int x,
    int y,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer)
{
    int const bw = g_font_scale.buf_w;
    int const lw = g_font_scale.layout_w;
    int const bh = g_font_scale.buf_h;
    int const lh = g_font_scale.layout_h;
    int x0 = font_scale_floor(x, bw, lw);
    int x1 = font_scale_floor(x + icon->width, bw, lw);
    int y0 = font_scale_floor(y, bh, lh);
    int y1 = font_scale_floor(y + icon->height, bh, lh);
    int written = 0;

    x0 = x0 < cl ? cl : x0;
    x1 = x1 > cr ? cr : x1;
    y0 = y0 < ct ? ct : y0;
    y1 = y1 > cb ? cb : y1;
    for( int py = y0; py < y1; py++ )
    {
        uint32_t const* const row = icon->pixels + (font_scale_owner(py, bh, lh) - y) * icon->width;
        for( int px = x0; px < x1; px++ )
        {
            uint32_t const argb = row[font_scale_owner(px, bw, lw) - x];
            if( (argb >> 24) == 0 )
                continue;
            pixel_buffer[py * stride + px] = toripixel_pack_argb8888(0xFF000000u | argb);
            written++;
        }
    }
    return written;
}

/* An icon's ARGB pixels at (x, y), clipped; alpha 0 is transparent. */
static int
font_draw_icon_pixels(
    struct ToriDraw_FontIcon const* icon,
    int x,
    int y,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer)
{
    int written = 0;

    assert(icon);
    if( !icon->pixels )
        return 0;
    if( g_font_scale.on )
        return font_draw_icon_pixels_scaled(icon, x, y, cl, ct, cr, cb, stride, pixel_buffer);
    for( int row = 0; row < icon->height; row++ )
    {
        int const py = y + row;
        if( py < ct || py >= cb )
            continue;
        for( int col = 0; col < icon->width; col++ )
        {
            int const px = x + col;
            uint32_t const argb = icon->pixels[row * icon->width + col];
            if( px < cl || px >= cr || (argb >> 24) == 0 )
                continue;
            pixel_buffer[py * stride + px] = toripixel_pack_argb8888(0xFF000000u | argb);
            written++;
        }
    }
    return written;
}

static int
font_draw_string_range(
    struct ToriDraw_Font const* font,
    char const* text,
    int len,
    int x,
    int y,
    int color,
    struct ToriDraw_FontStyle style,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer,
    bool markup)
{
    assert(font && text && len > 0 && pixel_buffer);

    int pixels_written = 0;
    int const space_adv = font_space_advance(font);
    int const ascent = font->line_height > 0 ? font->line_height : 1;
    int const underline_y = y + ascent + 1;
    /* Reference puts the strike 0.7 of the ascent down from the line top
     * (deob class671: `(int)(ascent * 0.7) + top`), which lands it across the
     * x-height rather than on the baseline. */
    int const strike_y = y + (ascent * 7) / 10;

    for( int i = 0; i < len; i++ )
    {
        unsigned char emit_char = 0;
        int const consumed =
            markup ? font_try_consume_markup(text, len, i, color, &style, &emit_char) : 0;
        if( consumed > 0 )
        {
            if( emit_char )
            {
                int const gi = font_glyph_index(font, emit_char);
                int const opaque_color = (int)(0xFF000000u | (uint32_t)style.color);
                int const adv = font_glyph_advance(font, gi);
                pixels_written += font_draw_glyph_pixels(
                    font,
                    gi,
                    x + font->offset_x[gi],
                    y + font->offset_y[gi],
                    opaque_color,
                    cl,
                    ct,
                    cr,
                    cb,
                    stride,
                    pixel_buffer);
                font_draw_style_rules(
                    &style, x, adv, underline_y, strike_y, cl, ct, cr, cb, stride, pixel_buffer);
                x += adv;
            }
            {
                int const icon = font_markup_icon(text, i, consumed);
                if( icon >= 0 )
                {
                    struct ToriDraw_FontIcon const* ic = &s_font_icons[icon];
                    pixels_written += font_draw_icon_pixels(
                        ic, x, y + ascent - ic->height, cl, ct, cr, cb, stride, pixel_buffer);
                    x += ic->width;
                }
            }
            i += consumed - 1;
            continue;
        }
        if( font_is_rs_space_char((unsigned char)text[i]) )
        {
            font_draw_style_rules(
                &style,
                x,
                space_adv,
                underline_y,
                strike_y,
                cl,
                ct,
                cr,
                cb,
                stride,
                pixel_buffer);
            x += space_adv;
            continue;
        }
        int const gi = font_glyph_index(font, (unsigned char)text[i]);
        int const opaque_color = (int)(0xFF000000u | (uint32_t)style.color);
        int const adv = font_glyph_advance(font, gi);
        pixels_written += font_draw_glyph_pixels(
            font,
            gi,
            x + font->offset_x[gi],
            y + font->offset_y[gi],
            opaque_color,
            cl,
            ct,
            cr,
            cb,
            stride,
            pixel_buffer);
        font_draw_style_rules(
            &style, x, adv, underline_y, strike_y, cl, ct, cr, cb, stride, pixel_buffer);
        x += adv;
    }
    return pixels_written;
}

static int
font_draw_string_shadow_range(
    struct ToriDraw_Font const* font,
    char const* text,
    int len,
    int x,
    int y,
    int cl,
    int ct,
    int cr,
    int cb,
    int stride,
    toripixel_t* pixel_buffer,
    bool markup)
{
    assert(font && text && len > 0 && pixel_buffer);

    int pixels_written = 0;
    int const shadow_color = (int)0xFF000000u;
    int const space_adv = font_space_advance(font);

    for( int i = 0; i < len; i++ )
    {
        unsigned char emit_char = 0;
        int const consumed =
            markup ? font_try_consume_markup(text, len, i, 0, NULL, &emit_char) : 0;
        if( consumed > 0 )
        {
            if( emit_char )
            {
                int const gi = font_glyph_index(font, emit_char);
                pixels_written += font_draw_glyph_pixels(
                    font,
                    gi,
                    x + font->offset_x[gi] + 1,
                    y + font->offset_y[gi] + 1,
                    shadow_color,
                    cl,
                    ct,
                    cr,
                    cb,
                    stride,
                    pixel_buffer);
                x += font_glyph_advance(font, gi);
            }
            /* An icon casts no shadow (class671 draws it once, in the main
             * pass); the pen still moves past it. */
            x += font_markup_icon_advance(text, i, consumed);
            i += consumed - 1;
            continue;
        }
        if( font_is_rs_space_char((unsigned char)text[i]) )
        {
            x += space_adv;
            continue;
        }
        int const gi = font_glyph_index(font, (unsigned char)text[i]);
        pixels_written += font_draw_glyph_pixels(
            font,
            gi,
            x + font->offset_x[gi] + 1,
            y + font->offset_y[gi] + 1,
            shadow_color,
            cl,
            ct,
            cr,
            cb,
            stride,
            pixel_buffer);
        x += font_glyph_advance(font, gi);
    }
    return pixels_written;
}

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
    toripixel_t* pixel_buffer)
{
    assert(font && view_port && text && pixel_buffer);

    if( !ToriDraw_FontValidate(font) )
    {
        assert(!"ToriDraw2D_DrawString: invalid font");
        return 0;
    }

    int pixels_written = 0;

    int cl = view_port->clip_left;
    int ct = view_port->clip_top;
    int cr = view_port->clip_right;
    int cb = view_port->clip_bottom;
    int stride = view_port->stride;

    y -= font->line_height;

    int const line_step = font->line_height > 0 ? font->line_height : 1;
    char const* rest = text;

    for( ;; )
    {
        int line_len = 0;
        int break_advance = 0;
        char const* break_at = font_next_line(rest, &line_len, &break_advance);

        int line_x = x;
        if( center && line_len > 0 )
            line_x -= font_measure_range(font, rest, line_len) / 2;

        if( line_len > 0 )
        {
            for( int pass=0;pass<ToriDraw_FontShadowPassCount(shadowed);++pass )
            {
                int dx,dy;ToriDraw_FontShadowOffset(shadowed,pass,&dx,&dy);
                pixels_written += font_draw_string_shadow_range(
                    font, rest, line_len, line_x+dx-1, y+dy-1, cl, ct, cr, cb, stride, pixel_buffer, true);
            }
            /* Every line here follows a `<br>` or a newline, which resets the
             * style (deob class671 method14556 "br"), so each starts afresh. */
            pixels_written += font_draw_string_range(
                font,
                rest,
                line_len,
                line_x,
                y,
                color,
                font_markup_style_init(color),
                cl,
                ct,
                cr,
                cb,
                stride,
                pixel_buffer,
                true);
        }

        if( break_advance == 0 )
            break;

        y += line_step;
        rest = break_at + break_advance;
    }

    return pixels_written;
}

/*
 * Plain text: one line, every byte its own glyph. For text the client did not
 * write for the game's own interfaces -- a plugin's label, a chrome caption --
 * where `<`, `@...@`, `<col=...>` and `<img=N>` are characters a person typed,
 * not markup (owner, 2026-12-03: "Do not allow markup"). Measuring and drawing
 * walk the same bytes the same way, so a measured box is the drawn one.
 */
int
ToriDraw_FontMeasurePlain(
    struct ToriDraw_Font* font,
    char const* text)
{
    int len;

    assert(font);
    assert(text);
    len = (int)strlen(text);
    if( len == 0 )
        return 0;
    return font_measure_range_mode(font, text, len, false);
}

void
ToriDraw_FontVisitGlyphsPlain(
    struct ToriDraw_Font* font,
    char const* text,
    int x,
    int y,
    int color_rgb,
    bool center,
    ToriDraw_FontGlyphCallback callback,
    void* ctx)
{
    int len;

    assert(font);
    assert(text);
    assert(callback);
    len = (int)strlen(text);
    if( len == 0 )
        return;
    if( center )
        x -= font_measure_range_mode(font, text, len, false) / 2;
    font_visit_glyphs_range(
        font, text, len, x, y, color_rgb, font_markup_style_init(color_rgb), callback, NULL, ctx, false);
}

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
    toripixel_t* pixel_buffer)
{
    int pixels_written = 0;
    int len;

    assert(font);
    assert(view_port);
    assert(text);
    assert(pixel_buffer);
    if( !ToriDraw_FontValidate(font) )
    {
        assert(!"ToriDraw2D_DrawStringPlain: invalid font");
        return 0;
    }
    len = (int)strlen(text);
    if( len == 0 )
        return 0;
    y -= font->line_height;
    if( center )
        x -= font_measure_range_mode(font, text, len, false) / 2;
    for( int pass = 0; pass < ToriDraw_FontShadowPassCount(shadowed); ++pass )
    {
        int dx, dy;
        ToriDraw_FontShadowOffset(shadowed, pass, &dx, &dy);
        pixels_written += font_draw_string_shadow_range(
            font, text, len, x + dx - 1, y + dy - 1, view_port->clip_left, view_port->clip_top,
            view_port->clip_right, view_port->clip_bottom, view_port->stride, pixel_buffer, false);
    }
    pixels_written += font_draw_string_range(
        font, text, len, x, y, color, font_markup_style_init(color), view_port->clip_left, view_port->clip_top,
        view_port->clip_right, view_port->clip_bottom, view_port->stride, pixel_buffer, false);
    return pixels_written;
}

static void
font_line_vertical_extents(
    struct ToriDraw_Font const* font,
    char const* text,
    int len,
    int* min_oy_out,
    int* visual_h_out)
{
    assert(font && min_oy_out && visual_h_out);

    int const fallback_h = font->line_height > 0 ? font->line_height : 1;
    int min_oy = 0;
    int max_bottom = 0;
    bool any = false;

    if( len <= 0 )
    {
        *min_oy_out = 0;
        *visual_h_out = fallback_h;
        return;
    }
    assert(text);

    for( int i = 0; i < len; i++ )
    {
        unsigned char emit_char = 0;
        int const consumed =
            font_try_consume_markup(text, len, i, 0, NULL, &emit_char);
        if( consumed > 0 )
        {
            if( emit_char )
            {
                int const gi = font_glyph_index(font, emit_char);
                if( font_glyph_drawable(font, gi) )
                {
                    int const oy = font->offset_y[gi];
                    int const bottom = oy + font->glyph_height[gi];
                    if( !any || oy < min_oy )
                        min_oy = oy;
                    if( !any || bottom > max_bottom )
                        max_bottom = bottom;
                    any = true;
                }
            }
            i += consumed - 1;
            continue;
        }
        if( font_is_rs_space_char((unsigned char)text[i]) )
            continue;

        int const gi = font_glyph_index(font, (unsigned char)text[i]);
        if( !font_glyph_drawable(font, gi) )
            continue;

        int const oy = font->offset_y[gi];
        int const bottom = oy + font->glyph_height[gi];
        if( !any || oy < min_oy )
            min_oy = oy;
        if( !any || bottom > max_bottom )
            max_bottom = bottom;
        any = true;
    }

    if( !any )
    {
        *min_oy_out = 0;
        *visual_h_out = fallback_h;
        return;
    }

    *min_oy_out = min_oy;
    *visual_h_out = max_bottom - min_oy;
    if( *visual_h_out <= 0 )
        *visual_h_out = fallback_h;
}

enum
{
    FONT_DRAW_BOX_MAX_LINES = TORIDRAW_FONT_BOX_MAX_LINES,
};

/** Glyph line box: max(offset_y + glyph_height) over drawable glyphs.
 *  Returns 0 when the font has no drawable glyphs. */
static int
font_line_box_height(struct ToriDraw_Font const* font)
{
    assert(font);

    int max_bottom = 0;
    bool any = false;

    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        if( !font_glyph_drawable(font, i) )
            continue;

        int const bottom = font->offset_y[i] + font->glyph_height[i];
        if( !any || bottom > max_bottom )
            max_bottom = bottom;
        any = true;
    }
    return any ? max_bottom : 0;
}

int
ToriDraw_FontLineBoxHeight(struct ToriDraw_Font const* font)
{
    assert(font);
    int const box = font_line_box_height(font);
    if( box > 0 )
        return box;
    return font->line_height > 0 ? font->line_height : 1;
}

static void
font_get_vertical_metrics(
    struct ToriDraw_Font const* font,
    int* max_ascent_out,
    int* max_descent_out)
{
    assert(font && max_ascent_out && max_descent_out);

    int const fallback_lh = font->line_height > 0 ? font->line_height : 1;
    int min_oy = 0;
    int max_bottom = 0;
    bool any = false;

    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
    {
        if( !font_glyph_drawable(font, i) )
            continue;

        int const oy = font->offset_y[i];
        int const bottom = oy + font->glyph_height[i];
        if( !any || oy < min_oy )
            min_oy = oy;
        if( !any || bottom > max_bottom )
            max_bottom = bottom;
        any = true;
    }

    if( !any )
    {
        *max_ascent_out = fallback_lh;
        *max_descent_out = 0;
        return;
    }

    int const ascent = fallback_lh;
    int max_ascent = ascent - min_oy;
    int max_descent = max_bottom - ascent;
    if( max_ascent <= 0 )
        max_ascent = fallback_lh;
    if( max_descent < 0 )
        max_descent = 0;
    *max_ascent_out = max_ascent;
    *max_descent_out = max_descent;
}

static bool
font_should_auto_wrap_text(
    int widget_height,
    int line_height,
    int max_ascent,
    int max_descent)
{
    int const resolved_lh = line_height > 0 ? line_height : 1;
    int const ascent = max_ascent > 0 ? max_ascent : 0;
    int const descent = max_descent > 0 ? max_descent : 0;
    int const height = widget_height > 0 ? widget_height : 0;
    return !(height < resolved_lh + ascent + descent && height < resolved_lh * 2);
}

static bool
font_segment_has_visible_content(
    char const* text,
    int len)
{
    if( len <= 0 )
        return false;
    assert(text);

    for( int i = 0; i < len; i++ )
    {
        if( font_is_rs_space_char((unsigned char)text[i]) )
            continue;

        unsigned char emit_char = 0;
        int const consumed =
            font_try_consume_markup(text, len, i, 0, NULL, &emit_char);
        if( consumed > 0 )
        {
            if( emit_char || font_markup_icon(text, i, consumed) >= 0 )
                return true;
            i += consumed - 1;
            continue;
        }
        return true;
    }
    return false;
}

static bool
font_append_draw_line(
    char const* lines[],
    int line_lens[],
    int* line_count,
    int max_lines,
    char const* start,
    int len)
{
    if( *line_count >= max_lines )
        return false;

    lines[*line_count] = start;
    line_lens[*line_count] = len;
    (*line_count)++;
    return true;
}

static bool
font_wrap_segment_emit(
    struct ToriDraw_Font* font,
    char const* text,
    int len,
    int max_width,
    char const* lines[],
    int line_lens[],
    int* line_count,
    int max_lines)
{
    if( len <= 0 )
        return font_append_draw_line(lines, line_lens, line_count, max_lines, text, 0);

    if( !font_segment_has_visible_content(text, len) )
        return font_append_draw_line(lines, line_lens, line_count, max_lines, text, 0);

    int const space_adv = font_space_advance(font);
    int cur_start = -1;
    int cur_len = 0;
    int cur_w = 0;
    int word_start = 0;

    for( int i = 0; i <= len; i++ )
    {
        bool const at_end = i == len;
        bool const is_space = !at_end && font_is_rs_space_char((unsigned char)text[i]);
        if( !at_end && !is_space )
            continue;

        int const word_len = i - word_start;
        if( word_len <= 0 )
        {
            word_start = at_end ? i : i + 1;
            continue;
        }

        int const word_w = font_measure_range(font, text + word_start, word_len);
        if( cur_len <= 0 )
        {
            cur_start = word_start;
            cur_len = word_len;
            cur_w = word_w;
        }
        else
        {
            int const candidate = cur_w + space_adv + word_w;
            if( candidate > max_width )
            {
                if( !font_append_draw_line(
                        lines, line_lens, line_count, max_lines, text + cur_start, cur_len) )
                    return false;
                cur_start = word_start;
                cur_len = word_len;
                cur_w = word_w;
            }
            else
            {
                cur_len = i - cur_start;
                cur_w = candidate;
            }
        }

        word_start = at_end ? i : i + 1;
    }

    if( cur_len > 0 )
        return font_append_draw_line(
            lines, line_lens, line_count, max_lines, text + cur_start, cur_len);

    return true;
}

static int
font_collect_draw_lines(
    struct ToriDraw_Font* font,
    char const* text,
    int w,
    int h,
    int line_height,
    char const* lines[],
    int line_lens[])
{
    int line_count = 0;
    assert(text);
    if( text[0] == '\0' )
        return 0;

    int const resolved_lh =
        line_height > 0 ? line_height : (font->line_height > 0 ? font->line_height : 1);
    int const logical_w = w > 0 ? w : 1;

    int max_ascent = resolved_lh;
    int max_descent = 0;
    font_get_vertical_metrics(font, &max_ascent, &max_descent);

    bool const auto_wrap =
        w > 0 && h > 0 &&
        font_should_auto_wrap_text(h, resolved_lh, max_ascent, max_descent);

    char const* rest = text;
    while( rest && rest[0] != '\0' && line_count < FONT_DRAW_BOX_MAX_LINES )
    {
        int segment_len = 0;
        int break_advance = 0;
        char const* break_at = font_next_line(rest, &segment_len, &break_advance);

        if( auto_wrap )
        {
            if( !font_wrap_segment_emit(
                    font,
                    rest,
                    segment_len,
                    logical_w,
                    lines,
                    line_lens,
                    &line_count,
                    FONT_DRAW_BOX_MAX_LINES) )
                break;
        }
        else
        {
            if( !font_append_draw_line(
                    lines, line_lens, &line_count, FONT_DRAW_BOX_MAX_LINES, rest, segment_len) )
                break;
        }

        if( break_advance == 0 )
            break;

        rest = break_at + break_advance;
    }

    return line_count;
}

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
    struct ToriDraw_FontBoxLine out[TORIDRAW_FONT_BOX_MAX_LINES])
{
    assert(font);
    assert(text);
    assert(out);

    char const* lines[FONT_DRAW_BOX_MAX_LINES];
    int line_lens[FONT_DRAW_BOX_MAX_LINES];
    int const line_count =
        font_collect_draw_lines(font, text, w, h, line_height, lines, line_lens);

    if( line_count <= 0 )
        return 0;

    int const resolved_lh =
        line_height > 0 ? line_height : (font->line_height > 0 ? font->line_height : 1);
    int const logical_w = w > 0 ? w : 1;
    int const font_ascent = font->line_height > 0 ? font->line_height : resolved_lh;

    int max_ascent = resolved_lh;
    int max_descent = 0;
    font_get_vertical_metrics(font, &max_ascent, &max_descent);

    int const block_h =
        line_count > 0 ? resolved_lh * (line_count - 1) + max_ascent + max_descent : max_ascent + max_descent;
    int const logical_h = h > 0 ? h : block_h;

    /* AbstractFont.drawLines vertical alignment (matches reference TextRenderer). */
    int base_y0 = max_ascent;
    if( y_align == 1 )
    {
        int const space =
            logical_h - max_ascent - max_descent - resolved_lh * (line_count - 1);
        base_y0 = max_ascent + space / 2;
    }
    else if( y_align == 2 )
        base_y0 = logical_h - max_descent - resolved_lh * (line_count - 1);

    /*
     * The style each line starts in (deob class671 method14513): drawLines
     * resets the style once, before its first line, and draws every line on
     * from where the one before it left off -- breakLines (method14532) hands
     * out bare substrings and the per-line draw (method14490) never resets.
     * Only a `<br>` does (method14556), so a colour set before a wrap is still
     * on after it. `cursor` walks the text in order, applying every token up
     * to each line's first byte.
     */
    int const text_len = (int)strlen(text);
    struct ToriDraw_FontStyle style = font_markup_style_init(color);
    char const* cursor = text;

    int written = 0;
    for( int i = 0; i < line_count; i++ )
    {
        if( line_lens[i] <= 0 )
            continue;

        while( cursor < lines[i] )
        {
            int brk = 0;
            if( font_line_break_at(cursor, &brk) )
            {
                style = font_markup_style_init(color);
                cursor += brk;
                continue;
            }
            int const consumed =
                font_try_consume_markup(text, text_len, (int)(cursor - text), color, &style, NULL);
            cursor += consumed > 0 ? consumed : 1;
        }

        int line_x = x;
        int const tw = font_measure_range(font, lines[i], line_lens[i]);
        if( x_align == 1 )
            line_x = x + (logical_w - tw) / 2;
        else if( x_align == 2 )
            line_x = x + logical_w - tw;

        out[written].text = lines[i];
        out[written].len = line_lens[i];
        out[written].x = line_x;
        out[written].y = y + base_y0 + i * resolved_lh - font_ascent;
        out[written].style = style;
        written++;
    }
    return written;
}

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
    toripixel_t* pixel_buffer)
{
    assert(font && view_port && text && pixel_buffer);

    if( !ToriDraw_FontValidate(font) )
    {
        assert(!"ToriDraw2D_DrawStringBox: invalid font");
        return 0;
    }

    struct ToriDraw_FontBoxLine lines[TORIDRAW_FONT_BOX_MAX_LINES];
    int const line_count = ToriDraw2D_LayoutStringBox(
        font, x, y, w, h, text, color, x_align, y_align, line_height, lines);

    int const cl = view_port->clip_left;
    int const ct = view_port->clip_top;
    int const cr = view_port->clip_right;
    int const cb = view_port->clip_bottom;
    int const stride = view_port->stride;

    int pixels_written = 0;
    for( int i = 0; i < line_count; i++ )
    {
        struct ToriDraw_FontBoxLine const* line = &lines[i];
        for( int pass=0;pass<ToriDraw_FontShadowPassCount(shadowed);++pass )
        {
            int dx,dy;ToriDraw_FontShadowOffset(shadowed,pass,&dx,&dy);
            pixels_written += font_draw_string_shadow_range(
                font, line->text, line->len, line->x+dx-1, line->y+dy-1, cl, ct, cr, cb, stride, pixel_buffer, true);
        }
        pixels_written += font_draw_string_range(
            font,
            line->text,
            line->len,
            line->x,
            line->y,
            color,
            line->style,
            cl,
            ct,
            cr,
            cb,
            stride,
            pixel_buffer,
            true);
    }

    return pixels_written;
}
