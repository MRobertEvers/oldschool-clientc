/*
 * The reference's text templates (cs2_text_template.h). Each step below
 * names the deob method it follows (src_osrs242_rl1_13_6/deob); the strings
 * are CP-1252 bytes where the reference's are Java strings.
 */
#include "cs2_text_template.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct Slice
{
    char const* p;
    size_t n;
};

/* An owned string (a field after unquoting). */
struct Owned
{
    char* p;
    size_t n;
};

enum
{
    VAR_INT,
    VAR_LONG,
    VAR_BOOL,
    VAR_STR,
};

/* One variable of class506: field6021 (int), field6024 (long), field6022
 * (Boolean, null included), field6023 (String). */
struct Var
{
    int kind;
    char* key;
    size_t key_len;
    int64_t num;  /* int, long; a bool's 0/1, or -1 for its null */
    char* str;    /* str */
    size_t str_len;
};

struct Ctx
{
    struct Var* vars;
    int var_count;
    int var_cap;
    int pronoun;
    char const* player_name;
    struct CS2TextTemplate_Buf* out;
};

/* ---- output ---------------------------------------------------------------- */

static void
put(
    struct Ctx* c,
    char const* p,
    size_t n)
{
    struct CS2TextTemplate_Buf* b = c->out;
    size_t const need = b->len + n + 1;
    if( need > b->cap )
    {
        size_t cap = b->cap ? b->cap : 64;
        while( cap < need )
            cap *= 2;
        b->text = ToriMem_Realloc(ToriMem_Script(), b->text, cap);
        assert(b->text);
        b->cap = cap;
    }
    if( n )
        memcpy(b->text + b->len, p, n);
    b->len += n;
    b->text[b->len] = '\0';
}

static void
puts_c(
    struct Ctx* c,
    char const* s)
{
    put(c, s, strlen(s));
}

static void
put_char(
    struct Ctx* c,
    char ch)
{
    put(c, &ch, 1);
}

static void
put_long(
    struct Ctx* c,
    int64_t v)
{
    char tmp[32];
    int const n = snprintf(tmp, sizeof(tmp), "%lld", (long long)v);
    put(c, tmp, (size_t)n);
}

/* ---- slices ---------------------------------------------------------------- */

static bool
eq(
    struct Slice s,
    char const* lit)
{
    size_t const n = strlen(lit);
    return s.n == n && memcmp(s.p, lit, n) == 0;
}

static bool
starts(
    struct Slice s,
    char const* lit)
{
    size_t const n = strlen(lit);
    return s.n >= n && memcmp(s.p, lit, n) == 0;
}

static struct Slice
sub(
    struct Slice s,
    size_t from,
    size_t to)
{
    struct Slice r;
    assert(from <= to);
    assert(to <= s.n);
    r.p = s.p + from;
    r.n = to - from;
    return r;
}

/* String.trim: every char <= ' ' off both ends. */
static struct Slice
trim(struct Slice s)
{
    while( s.n && (unsigned char)s.p[0] <= ' ' )
    {
        s.p++;
        s.n--;
    }
    while( s.n && (unsigned char)s.p[s.n - 1] <= ' ' )
        s.n--;
    return s;
}

/* String.indexOf(ch, from): -1 when absent; a negative from is 0. */
static long
index_of(
    struct Slice s,
    char ch,
    long from)
{
    if( from < 0 )
        from = 0;
    for( size_t i = (size_t)from; i < s.n; i++ )
        if( s.p[i] == ch )
            return (long)i;
    return -1;
}

/* Integer.parseInt / Long.parseLong: a sign, then one or more digits, in
 * range; false for anything else (the reference's NumberFormatException). */
static bool
parse_long(
    struct Slice s,
    int64_t lo,
    int64_t hi,
    int64_t* out)
{
    size_t i = 0;
    bool neg = false;
    uint64_t v = 0;
    uint64_t const magnitude_max = (uint64_t)INT64_MAX + 1u;
    if( s.n == 0 )
        return false;
    if( s.p[0] == '-' || s.p[0] == '+' )
    {
        neg = s.p[0] == '-';
        i = 1;
        if( s.n == 1 )
            return false;
    }
    for( ; i < s.n; i++ )
    {
        if( s.p[i] < '0' || s.p[i] > '9' )
            return false;
        if( v > (magnitude_max - (uint64_t)(s.p[i] - '0')) / 10u )
            return false;
        v = v * 10u + (uint64_t)(s.p[i] - '0');
    }
    if( neg )
    {
        /* -lo as a magnitude: lo + 1 is negatable, then one more. */
        if( v > (uint64_t)(-(lo + 1)) + 1u )
            return false;
        *out = v == magnitude_max ? INT64_MIN : -(int64_t)v;
        return true;
    }
    if( v > (uint64_t)hi )
        return false;
    *out = (int64_t)v;
    return true;
}

static bool
parse_int(
    struct Slice s,
    int32_t* out)
{
    int64_t v = 0;
    if( !parse_long(s, INT32_MIN, INT32_MAX, &v) )
        return false;
    *out = (int32_t)v;
    return true;
}

/* ---- split ----------------------------------------------------------------- */

/* String.split(<one char>) with no limit: trailing empty parts dropped, the
 * whole string when the char is absent. Writes the first two parts; returns
 * the count. */
static int
split2(
    struct Slice s,
    char ch,
    struct Slice* a,
    struct Slice* b)
{
    size_t start = 0;
    int count = 0;
    int kept = 0;
    struct Slice parts[2] = { { s.p, 0 }, { s.p, 0 } };

    if( index_of(s, ch, 0) < 0 )
    {
        *a = s;
        b->p = s.p + s.n;
        b->n = 0;
        return 1;
    }
    for( size_t i = 0; i <= s.n; i++ )
    {
        if( i < s.n && s.p[i] != ch )
            continue;
        if( count < 2 )
            parts[count] = sub(s, start, i);
        count++;
        if( i > start )
            kept = count; /* the last non-empty part */
        start = i + 1;
    }
    *a = parts[0];
    *b = parts[1];
    return kept;
}

/* String.split("[<>=!]+"): runs of those chars split; a leading run leaves a
 * leading empty part; trailing empty parts dropped. First two, and the count. */
static bool
is_cmp(char ch)
{
    return ch == '<' || ch == '>' || ch == '=' || ch == '!';
}

static int
split_cmp(
    struct Slice s,
    struct Slice* a,
    struct Slice* b)
{
    size_t i = 0;
    size_t start = 0;
    int count = 0;
    int kept = 0;
    bool any = false;
    struct Slice parts[2] = { { s.p, 0 }, { s.p, 0 } };

    for( size_t k = 0; k < s.n; k++ )
        any = any || is_cmp(s.p[k]);
    if( !any )
    {
        *a = s;
        b->p = s.p + s.n;
        b->n = 0;
        return 1;
    }
    while( i <= s.n )
    {
        if( i < s.n && !is_cmp(s.p[i]) )
        {
            i++;
            continue;
        }
        if( count < 2 )
            parts[count] = sub(s, start, i);
        count++;
        if( i > start )
            kept = count;
        while( i < s.n && is_cmp(s.p[i]) )
            i++;
        start = i;
        if( i == s.n )
        {
            /* A run that ends the string leaves only an empty part, dropped. */
            break;
        }
    }
    *a = parts[0];
    *b = parts[1];
    return kept;
}

static void
owned_free(
    struct Owned* f,
    int n)
{
    for( int i = 0; i < n; i++ )
        ToriMem_Free(ToriMem_Script(), f[i].p);
    ToriMem_Free(ToriMem_Script(), f);
}

/* method7578 and the replaceAll that follows it at every call site: a field
 * in quotes loses them (not one that ends in an escaped quote), every \" is a
 * quote, every \, a comma. */
static struct Owned
unquote(struct Slice s)
{
    struct Owned o;
    size_t w = 0;
    if( s.n >= 1 && s.p[0] == '"' )
    {
        if( s.n == 1 )
            s.n = 0;
        else if( s.p[s.n - 1] == '"' && !(s.n >= 2 && s.p[s.n - 2] == '\\') )
            s = sub(s, 1, s.n - 1);
    }
    o.p = ToriMem_Alloc(ToriMem_Script(), s.n + 1);
    assert(o.p);
    for( size_t i = 0; i < s.n; i++ )
    {
        if( s.p[i] == '\\' && i + 1 < s.n && s.p[i + 1] == '"' )
            continue;
        o.p[w++] = s.p[i];
    }
    o.n = w;
    /* The second pass, replaceAll("\\\\,", ","), on what the first left. */
    w = 0;
    for( size_t i = 0; i < o.n; i++ )
    {
        if( o.p[i] == '\\' && i + 1 < o.n && o.p[i + 1] == ',' )
            continue;
        o.p[w++] = o.p[i];
    }
    o.n = w;
    o.p[w] = '\0';
    return o;
}

/* split("(?<!\\\\),", -1) and the unquoting each part gets (method9446,
 * the cond arm, method1909): every comma not after a backslash, empty
 * parts kept. */
static struct Owned*
split_fields(
    struct Slice s,
    int* out_count)
{
    int n = 1;
    int k = 0;
    size_t start = 0;
    struct Owned* f;
    for( size_t i = 0; i < s.n; i++ )
        if( s.p[i] == ',' && !(i > 0 && s.p[i - 1] == '\\') )
            n++;
    f = ToriMem_Calloc(ToriMem_Script(), (size_t)n, sizeof(*f));
    assert(f);
    for( size_t i = 0; i <= s.n; i++ )
    {
        if( i < s.n && !(s.p[i] == ',' && !(i > 0 && s.p[i - 1] == '\\')) )
            continue;
        f[k++] = unquote(sub(s, start, i));
        start = i + 1;
    }
    assert(k == n);
    *out_count = n;
    return f;
}

static struct Slice
owned_slice(struct Owned const* o)
{
    struct Slice s;
    s.p = o->p;
    s.n = o->n;
    return s;
}

/* ---- the variables (class506) --------------------------------------------- */

static struct Var*
var_find(
    struct Ctx* c,
    int kind,
    struct Slice key)
{
    for( int i = 0; i < c->var_count; i++ )
    {
        struct Var* v = &c->vars[i];
        if( v->kind == kind && v->key_len == key.n && memcmp(v->key, key.p, key.n) == 0 )
            return v;
    }
    return NULL;
}

static struct Var*
var_put(
    struct Ctx* c,
    int kind,
    struct Slice key)
{
    struct Var* v = var_find(c, kind, key);
    if( v )
        return v;
    if( c->var_count == c->var_cap )
    {
        c->var_cap = c->var_cap ? c->var_cap * 2 : 8;
        c->vars = ToriMem_Realloc(ToriMem_Script(), c->vars, (size_t)c->var_cap * sizeof(*c->vars));
        assert(c->vars);
    }
    v = &c->vars[c->var_count++];
    memset(v, 0, sizeof(*v));
    v->kind = kind;
    v->key = ToriMem_Alloc(ToriMem_Script(), key.n + 1);
    assert(v->key);
    memcpy(v->key, key.p, key.n);
    v->key[key.n] = '\0';
    v->key_len = key.n;
    return v;
}

/* method11262 / method11258: -1 when unset. */
static int64_t
num_get(
    struct Ctx* c,
    int kind,
    struct Slice key)
{
    struct Var const* v = var_find(c, kind, key);
    return v ? v->num : -1;
}

/* method11229: 1, 0, or -1 for unset or null. */
static int
bool_get(
    struct Ctx* c,
    struct Slice key)
{
    struct Var const* v = var_find(c, VAR_BOOL, key);
    return v ? (int)v->num : -1;
}

/* method9955: the str, else the player's name for str_name, else NULL. */
static bool
str_get(
    struct Ctx* c,
    struct Slice key,
    struct Slice* out)
{
    struct Var const* v = var_find(c, VAR_STR, key);
    if( v )
    {
        out->p = v->str;
        out->n = v->str_len;
        return true;
    }
    if( eq(key, "str_name") )
    {
        out->p = c->player_name;
        out->n = strlen(c->player_name);
        return true;
    }
    return false;
}

/* ---- numbers (method6990, method1075, method8519) ------------------------- */

static void
put_grouped(
    struct Ctx* c,
    char const* digits,
    size_t n)
{
    size_t first = n % 3;
    if( first == 0 )
        first = 3;
    if( first > n )
        first = n;
    put(c, digits, first);
    for( size_t i = first; i < n; i += 3 )
    {
        put_char(c, ',');
        put(c, digits + i, 3);
    }
}

static void
put_fixed(
    struct Ctx* c,
    int64_t v,
    int dec,
    bool group,
    bool trim_zeros)
{
    char digits[32];
    bool const neg = v < 0;
    uint64_t const a = neg ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    size_t const nd = (size_t)snprintf(digits, sizeof(digits), "%llu", (unsigned long long)a);

    if( neg )
        put_char(c, '-');
    if( dec <= 0 )
    {
        if( group )
            put_grouped(c, digits, nd);
        else
            put(c, digits, nd);
        return;
    }
    {
        size_t const total = nd > (size_t)dec ? nd : (size_t)dec + 1;
        size_t const pad = total - nd;
        size_t const int_len = total - (size_t)dec;
        char* s = ToriMem_Alloc(ToriMem_Script(), total);
        size_t frac_len = (size_t)dec;
        assert(s);
        memset(s, '0', pad);
        memcpy(s + pad, digits, nd);
        if( group )
            put_grouped(c, s, int_len);
        else
            put(c, s, int_len);
        if( trim_zeros )
            while( frac_len > 0 && s[int_len + frac_len - 1] == '0' )
                frac_len--;
        if( frac_len > 0 )
        {
            put_char(c, '.');
            put(c, s + int_len, frac_len);
        }
        ToriMem_Free(ToriMem_Script(), s);
    }
}

static size_t
digit_count(uint64_t a)
{
    char tmp[32];
    return (size_t)snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)a);
}

static void
put_scaled(
    struct Ctx* c,
    int64_t v,
    int width,
    int dec,
    bool trim_zeros)
{
    bool const neg = v < 0;
    uint64_t const a = neg ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    uint64_t div = 0;
    char const* suffix = "";

    if( (int64_t)digit_count(a) > width )
    {
        if( a >= 100u )
        {
            if( (int64_t)digit_count(a / 1000u) <= width )
            {
                div = 1000u;
                suffix = "K";
            }
            else if( a >= 100000u )
            {
                if( (int64_t)digit_count(a / 1000000u) <= width )
                {
                    div = 1000000u;
                    suffix = "M";
                }
                else if( a >= 100000000u && (int64_t)digit_count(a / 1000000000u) <= width )
                {
                    div = 1000000000u;
                    suffix = "B";
                }
            }
        }
    }
    if( div == 0 )
    {
        put_long(c, v);
        return;
    }
    {
        uint64_t x = a;
        for( int k = 0; k < dec; k++ )
            x *= 10u;
        if( neg )
            put_char(c, '-');
        put_fixed(c, (int64_t)(x / div), dec, false, trim_zeros);
        puts_c(c, suffix);
    }
}

/* The UTC date `days` after 1970-01-01, as day, month (0-11) and year. */
static void
civil_from_days(
    int64_t days,
    int* d,
    int* m,
    int64_t* y)
{
    int64_t const z = days + 719468;
    int64_t const era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t const doe = z - era * 146097;
    int64_t const yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t const doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t const mp = (5 * doy + 2) / 153;
    int const mon = (int)(mp < 10 ? mp + 3 : mp - 9);
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = mon - 1;
    *y = yoe + era * 400 + (mon <= 2);
}

/* method7414: "<n>[_z]": n decimals (0 when empty), trailing zeros kept with _z. */
static void
parse_places(
    struct Slice spec,
    int* dec,
    bool* trim_zeros)
{
    int32_t v = 0;
    *trim_zeros = true;
    if( spec.n >= 2 && spec.p[spec.n - 2] == '_' && spec.p[spec.n - 1] == 'z' )
    {
        *trim_zeros = false;
        spec.n -= 2;
    }
    *dec = spec.n && parse_int(spec, &v) ? v : 0;
}

/* ---- the tags ---------------------------------------------------------------- */

static void expand(struct Ctx* c, struct Slice s);

/* class6.method247: the font's own markup, kept as written. */
static bool
is_markup(struct Slice t)
{
    return starts(t, "col=") || eq(t, "/col") || starts(t, "u=") || eq(t, "u") || eq(t, "/u") ||
           starts(t, "shad=") || eq(t, "shad") || eq(t, "/shad") || starts(t, "str=") || eq(t, "str") ||
           eq(t, "/str") || eq(t, "br") || eq(t, "lt") || eq(t, "gt") || starts(t, "img=") || eq(t, "at");
}

static void
lower_ascii(
    struct Slice s,
    char* out,
    size_t cap)
{
    size_t i = 0;
    for( ; i < s.n && i + 1 < cap; i++ )
        out[i] = (char)(s.p[i] >= 'A' && s.p[i] <= 'Z' ? s.p[i] + 32 : s.p[i]);
    out[i] = '\0';
}

static bool
fmt_starts(
    char const* fmt,
    char const* lit,
    struct Slice* rest)
{
    size_t const n = strlen(lit);
    if( strncmp(fmt, lit, n) != 0 )
        return false;
    rest->p = fmt + n;
    rest->n = strlen(fmt + n);
    return true;
}

/* method5563's formats (spacer, percent, date, spacer_/decimal_/scale_/
 * percent_/zeropad_), applied to a number. Rev 243 formats a long_ tag as
 * well as an int_ tag: both arms of its dispatcher (ry.av in RuneLite
 * 1.13.9's injected client) call one formatter, xn.at(long, String, yy, int),
 * the int widened with i2l. 241 and 242 wrote a long plain whatever the
 * format (242 rj.ao, case 1: Long.toString). The scripts moved with it:
 * through 242 xpdrops_setbar wrote the Total XP counter with
 * ~stats_tostring_totalxp (commas from CS2, two ints); 243's writes
 * `<long_0:spacer>`, which the 242 handling printed as "92422". */
static void
put_formatted(
    struct Ctx* c,
    int64_t v,
    struct Slice fmt_part)
{
    static char const* const k_month[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    };
    struct Slice rest;
    char fmt[64];

    lower_ascii(fmt_part, fmt, sizeof(fmt));
    if( strcmp(fmt, "spacer") == 0 )
        put_fixed(c, v, 0, true, true);
    else if( strcmp(fmt, "percent") == 0 )
    {
        put_fixed(c, v, 0, false, true);
        put_char(c, '%');
    }
    else if( strcmp(fmt, "date") == 0 )
    {
        if( v >= 0 && v < 364868 )
        {
            int d, m;
            int64_t y;
            char tmp[64];
            civil_from_days(v + 11745, &d, &m, &y);
            snprintf(tmp, sizeof(tmp), "%d-%s-%lld", d, k_month[m], (long long)y);
            puts_c(c, tmp);
        }
        else
            put_char(c, '-');
    }
    else if( fmt_starts(fmt, "spacer_", &rest) )
    {
        int dec;
        bool tz;
        parse_places(rest, &dec, &tz);
        put_fixed(c, v, dec, true, tz);
    }
    else if( fmt_starts(fmt, "decimal_", &rest) )
    {
        int dec;
        bool tz;
        parse_places(rest, &dec, &tz);
        put_fixed(c, v, dec, false, tz);
    }
    else if( fmt_starts(fmt, "scale_", &rest) )
    {
        /* method6177: "<width>[_<decimals>][_z]". */
        struct Slice w, d;
        int32_t width = 0, dec = 0;
        bool tz = true;
        if( rest.n >= 2 && rest.p[rest.n - 2] == '_' && rest.p[rest.n - 1] == 'z' )
        {
            tz = false;
            rest.n -= 2;
        }
        int const parts = split2(rest, '_', &w, &d);
        if( parts >= 1 )
            (void)parse_int(w, &width);
        if( parts > 1 )
            (void)parse_int(d, &dec);
        put_scaled(c, v, width, dec, tz);
    }
    else if( fmt_starts(fmt, "percent_", &rest) )
    {
        int dec;
        bool tz;
        parse_places(rest, &dec, &tz);
        put_fixed(c, v, dec, false, tz);
        put_char(c, '%');
    }
    else if( fmt_starts(fmt, "zeropad_", &rest) )
    {
        int32_t width = 0;
        (void)parse_int(rest, &width);
        if( v >= 0 )
        {
            size_t const nd = digit_count((uint64_t)v);
            for( size_t k = nd; (int64_t)k < width; k++ )
                put_char(c, '0');
        }
        put_long(c, v);
    }
    else
    {
        /* An unknown format, and time_ (not modelled): the plain number. */
        put_long(c, v);
    }
}

/* method5563: an int variable set, or written in its format. */
static void
tag_int(
    struct Ctx* c,
    struct Slice t)
{
    struct Slice name, value, fmt_part;

    if( split2(t, '=', &name, &value) != 1 )
    {
        int32_t parsed = 0;
        struct Var* var = var_put(c, VAR_INT, name);
        if( eq(value, "pronoun") )
            var->num = c->pronoun;
        else
            var->num = parse_int(value, &parsed) ? parsed : 0;
        return;
    }
    if( split2(t, ':', &name, &fmt_part) == 1 )
    {
        put_long(c, (int32_t)num_get(c, VAR_INT, name));
        return;
    }
    put_formatted(c, (int32_t)num_get(c, VAR_INT, name), fmt_part);
}

/* The long arm of method10940: set, or written in its format (put_formatted
 * says which revision gave a long one). */
static void
tag_long(
    struct Ctx* c,
    struct Slice t)
{
    struct Slice name, value, fmt_part;
    if( split2(t, '=', &name, &value) != 1 )
    {
        int64_t parsed = 0;
        var_put(c, VAR_LONG, name)->num = parse_long(value, INT64_MIN, INT64_MAX, &parsed) ? parsed : 0;
        return;
    }
    if( split2(t, ':', &name, &fmt_part) == 1 )
    {
        put_long(c, num_get(c, VAR_LONG, name));
        return;
    }
    put_formatted(c, num_get(c, VAR_LONG, name), fmt_part);
}

/* Java's Character.toLowerCase / toUpperCase over a CP-1252 byte. */
static char
case_byte(
    char ch,
    bool upper)
{
    unsigned char const b = (unsigned char)ch;
    if( upper )
    {
        if( (b >= 'a' && b <= 'z') || (b >= 0xE0 && b <= 0xFE && b != 0xF7) )
            return (char)(b - 32);
        if( b == 0x9A || b == 0x9C || b == 0x9E )
            return (char)(b - 16);
        if( b == 0xFF )
            return (char)0x9F;
        return ch;
    }
    if( (b >= 'A' && b <= 'Z') || (b >= 0xC0 && b <= 0xDE && b != 0xD7) )
        return (char)(b + 32);
    if( b == 0x8A || b == 0x8C || b == 0x8E )
        return (char)(b + 16);
    if( b == 0x9F )
        return (char)0xFF;
    return ch;
}

/* method13641: a str variable set, or written (:lower / :upper leave <tags>
 * and @col@ codes as they are). */
static void
tag_str(
    struct Ctx* c,
    struct Slice t)
{
    struct Slice name, fmt_part, v;
    long const at = index_of(t, '=', 0);
    char fmt[16];
    bool upper;

    if( at >= 0 )
    {
        struct Owned o = unquote(sub(t, (size_t)at + 1, t.n));
        struct Var* var = var_put(c, VAR_STR, sub(t, 0, (size_t)at));
        ToriMem_Free(ToriMem_Script(), var->str);
        var->str = o.p;
        var->str_len = o.n;
        return;
    }
    if( split2(t, ':', &name, &fmt_part) == 1 )
    {
        if( str_get(c, name, &v) )
            put(c, v.p, v.n);
        return;
    }
    if( !str_get(c, name, &v) )
        return;
    lower_ascii(fmt_part, fmt, sizeof(fmt));
    if( strcmp(fmt, "lower") != 0 && strcmp(fmt, "upper") != 0 )
    {
        put(c, v.p, v.n);
        return;
    }
    upper = strcmp(fmt, "upper") == 0;
    for( size_t i = 0; i < v.n; )
    {
        long end = -1;
        if( v.p[i] == '<' )
            end = index_of(v, '>', (long)i + 1);
        else if( v.p[i] == '@' )
            end = index_of(v, '@', (long)i + 1);
        if( end >= 0 )
        {
            put(c, v.p + i, (size_t)end + 1 - i);
            i = (size_t)end + 1;
            continue;
        }
        put_char(c, case_byte(v.p[i], upper));
        i++;
    }
}

/* Case 5 of method10940: a bool set (0, 1, else null), or written 1/0/-1. */
static void
tag_bool(
    struct Ctx* c,
    struct Slice t)
{
    struct Slice name, value;
    if( split2(t, '=', &name, &value) != 1 )
    {
        int32_t parsed = -1;
        if( !parse_int(value, &parsed) )
            parsed = -1;
        var_put(c, VAR_BOOL, name)->num = parsed == 0 || parsed == 1 ? parsed : -1;
        return;
    }
    put_long(c, bool_get(c, t));
}

/* method9446: the alternative the selector names, the last when it names
 * none, expanded in turn. */
static void
tag_switch(
    struct Ctx* c,
    struct Slice t)
{
    int n = 0;
    struct Owned* f = split_fields(t, &n);
    int64_t sel = -1;
    if( n >= 2 )
    {
        struct Slice const s1 = owned_slice(&f[1]);
        if( eq(s1, "pronoun") )
            sel = c->pronoun;
        else if( starts(s1, "int") )
            sel = (int32_t)num_get(c, VAR_INT, s1);
        else
            sel = bool_get(c, s1);
    }
    expand(c, owned_slice(&f[sel >= 0 && sel < n - 2 ? (int)sel + 2 : n - 1]));
    owned_free(f, n);
}

/* The comparison between the two parts of a cond's test, as written: the
 * test with the first part cut off the front and the second off the back. */
static bool
cmp_op(
    struct Slice test,
    struct Slice a,
    struct Slice b,
    struct Slice* op)
{
    if( a.n + b.n > test.n )
        return false;
    *op = sub(test, a.n, test.n - b.n);
    return true;
}

/* Case 4 of method10940: cond,<test>,<then>,<else>. */
static void
tag_cond(
    struct Ctx* c,
    struct Slice t)
{
    int n = 0;
    struct Owned* f = split_fields(t, &n);
    int r = -1; /* the Boolean: -1 null */

    if( n != 4 )
    {
        owned_free(f, n);
        return;
    }
    {
        struct Slice const test = trim(owned_slice(&f[1]));
        struct Slice a, b, op;
        if( starts(test, "bool") )
        {
            if( split_cmp(test, &a, &b) == 1 )
                r = bool_get(c, test);
            else if( cmp_op(test, a, b, &op) )
            {
                int const x = bool_get(c, trim(a));
                int const y = bool_get(c, trim(b));
                if( eq(op, "=") )
                    r = x == y;
                else if( eq(op, "!") )
                    r = x != y;
            }
        }
        else if( starts(test, "!") )
        {
            int const x = bool_get(c, sub(test, 1, test.n));
            if( x >= 0 )
                r = !x;
        }
        else if( starts(test, "str") )
        {
            struct Slice v;
            r = str_get(c, test, &v) && v.n > 0;
        }
        else if( split_cmp(test, &a, &b) >= 2 && cmp_op(test, a, b, &op) )
        {
            int32_t const x = (int32_t)num_get(c, VAR_INT, trim(a));
            struct Slice const rhs = trim(b);
            int32_t y = -1;
            if( starts(rhs, "int") )
                y = (int32_t)num_get(c, VAR_INT, rhs);
            else if( !parse_int(rhs, &y) )
                y = -1;
            if( eq(op, "=") )
                r = x == y;
            else if( eq(op, "!") )
                r = x != y;
            else if( eq(op, "<") )
                r = x < y;
            else if( eq(op, "<=") )
                r = x <= y;
            else if( eq(op, ">") )
                r = x > y;
            else if( eq(op, ">=") )
                r = x >= y;
        }
    }
    expand(c, owned_slice(&f[r == 1 ? 2 : 3]));
    owned_free(f, n);
}

/* method1909: text_pronoun(<a>,<b>,<c>), the pronoun's alternative as it is. */
static void
tag_text_pronoun(
    struct Ctx* c,
    struct Slice t)
{
    int n = 0;
    struct Owned* f;
    if( c->pronoun < 0 || c->pronoun > 2 || t.n == 0 || t.p[t.n - 1] != ')' )
        return;
    f = split_fields(sub(t, 13, t.n - 1), &n);
    if( c->pronoun < n )
        put(c, f[c->pronoun].p, f[c->pronoun].n);
    owned_free(f, n);
}

static void
tag(
    struct Ctx* c,
    struct Slice t)
{
    if( is_markup(t) )
    {
        put_char(c, '<');
        put(c, t.p, t.n);
        put_char(c, '>');
    }
    else if( starts(t, "int") )
        tag_int(c, t);
    else if( starts(t, "long") )
        tag_long(c, t);
    else if( starts(t, "str") )
        tag_str(c, t);
    else if( starts(t, "bool") )
        tag_bool(c, t);
    else if( starts(t, "switch") )
        tag_switch(c, t);
    else if( starts(t, "cond") )
        tag_cond(c, t);
    else if( starts(t, "text_pronoun(") )
        tag_text_pronoun(c, t);
    else
    {
        put_char(c, '<');
        put(c, t.p, t.n);
        put_char(c, '>');
    }
}

/* ---- the scan (method10940, method9092, method5372, method2019) ----------- */

/* The first `<` at or after `from` that no backslash escapes, or -1. */
static long
find_open(
    struct Slice s,
    long from)
{
    long i;
    for( i = index_of(s, '<', from); i != -1; i = index_of(s, '<', i + 1) )
        if( i <= 0 || s.p[i - 1] != '\\' )
            break;
    return i;
}

static long
find_close(
    struct Slice s,
    long from)
{
    long i;
    for( i = index_of(s, '>', from); i != -1; i = index_of(s, '>', i + 1) )
        if( i <= 0 || s.p[i - 1] != '\\' )
            break;
    return i;
}

/* method2019: the `>` that closes the tag opened before `from`, tags nested
 * inside it counted, or -1. */
static long
tag_end(
    struct Slice s,
    long from)
{
    long at = from;
    int depth = 1;
    while( depth > 0 )
    {
        long const open = find_open(s, at);
        long const close = find_close(s, at);
        if( close == -1 )
            return -1;
        if( open > -1 && open < close )
        {
            at = open + 1;
            depth++;
            continue;
        }
        at = close + 1;
        depth--;
    }
    return at - 1;
}

/* method5372: a cond's first two commas are passed before nesting counts. */
static long
tag_close(
    struct Slice s,
    long from)
{
    long first, second;
    if( !starts(sub(s, (size_t)from, s.n), "cond") )
        return tag_end(s, from);
    first = index_of(s, ',', from);
    second = index_of(s, ',', first + 1);
    if( second == -1 )
        return -1;
    return tag_end(s, second + 1);
}

static void
expand(
    struct Ctx* c,
    struct Slice s)
{
    long last = -1;
    for( ;; )
    {
        long const open = find_open(s, last + 1);
        if( open == -1 )
        {
            put(c, s.p + (last + 1), s.n - (size_t)(last + 1));
            return;
        }
        put(c, s.p + (last + 1), (size_t)(open - (last + 1)));
        last = tag_close(s, open + 1);
        if( last == -1 )
            return; /* an unclosed tag ends the text there */
        tag(c, sub(s, (size_t)open + 1, (size_t)last));
    }
}

/* ---- entry points ---------------------------------------------------------- */

int
CS2TextTemplate_HasTag(
    char const* text,
    size_t len)
{
    struct Slice s;
    assert(text || len == 0);
    s.p = text;
    s.n = len;
    return find_open(s, 0) != -1;
}

size_t
CS2TextTemplate_Expand(
    char const* text,
    size_t len,
    int pronoun,
    char const* player_name,
    struct CS2TextTemplate_Buf* out)
{
    struct Ctx c;
    struct Slice s;
    assert(text || len == 0);
    assert(player_name);
    assert(out);
    memset(&c, 0, sizeof(c));
    c.pronoun = pronoun;
    c.player_name = player_name;
    c.out = out;
    out->len = 0;
    put(&c, "", 0);
    s.p = text;
    s.n = len;
    expand(&c, s);
    for( int i = 0; i < c.var_count; i++ )
    {
        ToriMem_Free(ToriMem_Script(), c.vars[i].key);
        ToriMem_Free(ToriMem_Script(), c.vars[i].str);
    }
    ToriMem_Free(ToriMem_Script(), c.vars);
    return out->len;
}

void
CS2TextTemplate_BufFree(struct CS2TextTemplate_Buf* buf)
{
    if( !buf )
        return;
    ToriMem_Free(ToriMem_Script(), buf->text);
    buf->text = NULL;
    buf->len = 0;
    buf->cap = 0;
}
