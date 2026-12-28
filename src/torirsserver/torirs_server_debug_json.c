#include "mem/torirs_mem.h"
#include "torirs_server_debug_json.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Parser                                                              */
/* ------------------------------------------------------------------ */

struct Parse
{
    struct ToriRSServerDJson* doc;
    size_t pos;
    int depth;
};

static void
skip_ws(struct Parse* p)
{
    while( p->pos < p->doc->text_len )
    {
        char c = p->doc->text[p->pos];

        if( c != ' ' && c != '\t' && c != '\n' && c != '\r' )
            break;
        p->pos++;
    }
}

static int parse_value(struct Parse* p);

static int
new_node(
    struct Parse* p,
    enum ToriRSServerDJsonKind kind)
{
    int index;

    if( p->doc->count >= TORIRSSERVER_DJSON_NODES_MAX )
        return -1;
    index = p->doc->count++;
    memset(&p->doc->nodes[index], 0, sizeof(p->doc->nodes[index]));
    p->doc->nodes[index].kind = kind;
    return index;
}

static int
parse_string(struct Parse* p)
{
    const char* t = p->doc->text;
    size_t start;
    int node;

    if( p->pos >= p->doc->text_len || t[p->pos] != '"' )
        return -1;
    start = ++p->pos;
    while( p->pos < p->doc->text_len && t[p->pos] != '"' )
    {
        if( t[p->pos] == '\\' )
            p->pos++;
        p->pos++;
    }
    if( p->pos >= p->doc->text_len )
        return -1;
    node = new_node(p, DJSON_STRING);
    if( node < 0 )
        return -1;
    p->doc->nodes[node].start = (int32_t)start;
    p->doc->nodes[node].length = (int32_t)(p->pos - start);
    p->pos++;
    p->doc->nodes[node].next = p->doc->count;
    return node;
}

static int
parse_container(
    struct Parse* p,
    int is_object)
{
    int node = new_node(p, is_object ? DJSON_OBJECT : DJSON_ARRAY);
    char close = is_object ? '}' : ']';

    if( node < 0 || ++p->depth > 64 )
        return -1;
    p->pos++;
    skip_ws(p);
    if( p->pos < p->doc->text_len && p->doc->text[p->pos] == close )
    {
        p->pos++;
        p->depth--;
        p->doc->nodes[node].next = p->doc->count;
        return node;
    }
    for( ;; )
    {
        skip_ws(p);
        if( is_object )
        {
            if( parse_string(p) < 0 )
                return -1;
            skip_ws(p);
            if( p->pos >= p->doc->text_len || p->doc->text[p->pos] != ':' )
                return -1;
            p->pos++;
            skip_ws(p);
            p->doc->nodes[node].children++;
        }
        if( parse_value(p) < 0 )
            return -1;
        p->doc->nodes[node].children++;
        skip_ws(p);
        if( p->pos >= p->doc->text_len )
            return -1;
        if( p->doc->text[p->pos] == ',' )
        {
            p->pos++;
            continue;
        }
        if( p->doc->text[p->pos] != close )
            return -1;
        p->pos++;
        break;
    }
    p->depth--;
    p->doc->nodes[node].next = p->doc->count;
    return node;
}

static int
parse_literal(
    struct Parse* p,
    const char* word,
    enum ToriRSServerDJsonKind kind)
{
    size_t n = strlen(word);
    int node;

    if( p->pos + n > p->doc->text_len || memcmp(p->doc->text + p->pos, word, n) != 0 )
        return -1;
    p->pos += n;
    node = new_node(p, kind);
    if( node >= 0 )
        p->doc->nodes[node].next = p->doc->count;
    return node;
}

static int
parse_number(struct Parse* p)
{
    const char* t = p->doc->text;
    int negative = 0;
    int64_t value = 0;
    int digits = 0;
    int node;

    if( t[p->pos] == '-' )
    {
        negative = 1;
        p->pos++;
    }
    while( p->pos < p->doc->text_len && t[p->pos] >= '0' && t[p->pos] <= '9' )
    {
        value = value * 10 + (t[p->pos] - '0');
        p->pos++;
        digits++;
    }
    if( !digits )
        return -1;
    /* A fraction or exponent is read and dropped: DAP sends none the debugger
     * uses, and truncation is the honest reading of one if it ever did. */
    if( p->pos < p->doc->text_len && t[p->pos] == '.' )
    {
        p->pos++;
        while( p->pos < p->doc->text_len && t[p->pos] >= '0' && t[p->pos] <= '9' )
            p->pos++;
    }
    if( p->pos < p->doc->text_len && (t[p->pos] == 'e' || t[p->pos] == 'E') )
    {
        p->pos++;
        if( p->pos < p->doc->text_len && (t[p->pos] == '+' || t[p->pos] == '-') )
            p->pos++;
        while( p->pos < p->doc->text_len && t[p->pos] >= '0' && t[p->pos] <= '9' )
            p->pos++;
    }
    node = new_node(p, DJSON_NUMBER);
    if( node < 0 )
        return -1;
    p->doc->nodes[node].number = negative ? -value : value;
    p->doc->nodes[node].next = p->doc->count;
    return node;
}

static int
parse_value(struct Parse* p)
{
    char c;

    skip_ws(p);
    if( p->pos >= p->doc->text_len )
        return -1;
    c = p->doc->text[p->pos];
    switch( c )
    {
    case '{':
        return parse_container(p, 1);
    case '[':
        return parse_container(p, 0);
    case '"':
        return parse_string(p);
    case 't':
        return parse_literal(p, "true", DJSON_TRUE);
    case 'f':
        return parse_literal(p, "false", DJSON_FALSE);
    case 'n':
        return parse_literal(p, "null", DJSON_NULL);
    default:
        if( c == '-' || (c >= '0' && c <= '9') )
            return parse_number(p);
        return -1;
    }
}

int
ToriRSServer_DJsonParse(
    struct ToriRSServerDJson* doc,
    const char* text,
    size_t len)
{
    struct Parse p;

    assert(doc);
    assert(text);
    doc->text = text;
    doc->text_len = len;
    doc->count = 0;
    p.doc = doc;
    p.pos = 0;
    p.depth = 0;
    if( parse_value(&p) != 0 )
        return 0;
    skip_ws(&p);
    return p.pos == len;
}

static int
string_equals(
    const struct ToriRSServerDJson* doc,
    int node,
    const char* key)
{
    const struct ToriRSServerDJsonNode* n = &doc->nodes[node];
    size_t klen = strlen(key);

    /* Keys the debugger asks for are plain ASCII, so an escaped key never
     * matches one -- comparing the raw bytes is exact for every key it uses. */
    return n->kind == DJSON_STRING && (size_t)n->length == klen &&
           memcmp(doc->text + n->start, key, klen) == 0;
}

int
ToriRSServer_DJsonGet(
    const struct ToriRSServerDJson* doc,
    int object,
    const char* key)
{
    int child;
    int i;

    assert(doc);
    assert(key);
    if( object < 0 || object >= doc->count || doc->nodes[object].kind != DJSON_OBJECT )
        return -1;
    child = object + 1;
    for( i = 0; i < doc->nodes[object].children; i += 2 )
    {
        int value = doc->nodes[child].next;

        if( string_equals(doc, child, key) )
            return value;
        child = doc->nodes[value].next;
    }
    return -1;
}

int
ToriRSServer_DJsonPath(
    const struct ToriRSServerDJson* doc,
    int node,
    const char* path)
{
    char key[64];

    assert(path);
    while( node >= 0 && *path )
    {
        size_t n = 0;

        while( path[n] && path[n] != '.' )
            n++;
        assert(n < sizeof(key));
        memcpy(key, path, n);
        key[n] = '\0';
        /* `breakpoints.0.line`: a number steps into an array. */
        if( node < doc->count && doc->nodes[node].kind == DJSON_ARRAY && key[0] >= '0' && key[0] <= '9' )
            node = ToriRSServer_DJsonAt(doc, node, atoi(key));
        else
            node = ToriRSServer_DJsonGet(doc, node, key);
        path += n;
        if( *path == '.' )
            path++;
    }
    return node;
}

int
ToriRSServer_DJsonAt(
    const struct ToriRSServerDJson* doc,
    int array,
    int index)
{
    int child;
    int i;

    assert(doc);
    if( array < 0 || array >= doc->count || doc->nodes[array].kind != DJSON_ARRAY )
        return -1;
    if( index < 0 || index >= doc->nodes[array].children )
        return -1;
    child = array + 1;
    for( i = 0; i < index; i++ )
        child = doc->nodes[child].next;
    return child;
}

int
ToriRSServer_DJsonLength(
    const struct ToriRSServerDJson* doc,
    int array)
{
    assert(doc);
    if( array < 0 || array >= doc->count || doc->nodes[array].kind != DJSON_ARRAY )
        return 0;
    return doc->nodes[array].children;
}

int64_t
ToriRSServer_DJsonInt(
    const struct ToriRSServerDJson* doc,
    int node,
    int64_t fallback)
{
    assert(doc);
    if( node < 0 || doc->nodes[node].kind != DJSON_NUMBER )
        return fallback;
    return doc->nodes[node].number;
}

int
ToriRSServer_DJsonBool(
    const struct ToriRSServerDJson* doc,
    int node,
    int fallback)
{
    assert(doc);
    if( node < 0 )
        return fallback;
    if( doc->nodes[node].kind == DJSON_TRUE )
        return 1;
    if( doc->nodes[node].kind == DJSON_FALSE )
        return 0;
    return fallback;
}

static int
hex_value(char c)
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
ToriRSServer_DJsonString(
    const struct ToriRSServerDJson* doc,
    int node,
    char* out,
    size_t cap)
{
    const char* s;
    int32_t i;
    size_t o = 0;

    assert(doc);
    assert(out);
    assert(cap > 0);
    out[0] = '\0';
    if( node < 0 || doc->nodes[node].kind != DJSON_STRING )
        return 0;
    s = doc->text + doc->nodes[node].start;
    for( i = 0; i < doc->nodes[node].length; i++ )
    {
        char c = s[i];

        if( c == '\\' && i + 1 < doc->nodes[node].length )
        {
            c = s[++i];
            switch( c )
            {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'u':
            {
                int v = 0;
                int k;

                if( i + 4 >= doc->nodes[node].length )
                {
                    out[0] = '\0';
                    return 0;
                }
                for( k = 1; k <= 4; k++ )
                {
                    int h = hex_value(s[i + k]);

                    if( h < 0 )
                    {
                        out[0] = '\0';
                        return 0;
                    }
                    v = v * 16 + h;
                }
                i += 4;
                /* Paths and names the debugger reads are ASCII; anything else
                 * decodes as '?' (the flat_json convention). */
                c = v < 0x80 ? (char)v : '?';
                break;
            }
            default:
                break; /* \" \\ \/ */
            }
        }
        if( o + 1 >= cap )
        {
            out[0] = '\0';
            return 0;
        }
        out[o++] = c;
    }
    out[o] = '\0';
    return 1;
}

/* ------------------------------------------------------------------ */
/* Writer                                                              */
/* ------------------------------------------------------------------ */

void
ToriRSServer_DJsonOutInit(struct ToriRSServerDJsonOut* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
}

void
ToriRSServer_DJsonOutFree(struct ToriRSServerDJsonOut* out)
{
    if( !out )
        return;
    ToriMem_Free(ToriMem_ServerNet(), out->data);
    memset(out, 0, sizeof(*out));
}

void
ToriRSServer_DJsonOutReset(struct ToriRSServerDJsonOut* out)
{
    assert(out);
    out->len = 0;
    out->depth = 0;
    memset(out->comma, 0, sizeof(out->comma));
    if( out->data )
        out->data[0] = '\0';
}

static void
put(
    struct ToriRSServerDJsonOut* out,
    const char* bytes,
    size_t n)
{
    if( out->len + n + 1 > out->cap )
    {
        size_t cap = out->cap ? out->cap : 1024;

        while( out->len + n + 1 > cap )
            cap *= 2;
        out->data = (char*)ToriMem_Realloc(ToriMem_ServerNet(), out->data, cap);
        assert(out->data);
        out->cap = cap;
    }
    memcpy(out->data + out->len, bytes, n);
    out->len += n;
    out->data[out->len] = '\0';
}

static void
put_escaped(
    struct ToriRSServerDJsonOut* out,
    const char* s)
{
    put(out, "\"", 1);
    for( ; *s; s++ )
    {
        unsigned char c = (unsigned char)*s;

        if( c == '"' || c == '\\' )
        {
            char esc[2] = { '\\', (char)c };

            put(out, esc, 2);
        }
        else if( c < 0x20 )
        {
            char esc[8];

            snprintf(esc, sizeof(esc), "\\u%04x", c);
            put(out, esc, 6);
        }
        else
        {
            put(out, (const char*)&c, 1);
        }
    }
    put(out, "\"", 1);
}

static void
item(
    struct ToriRSServerDJsonOut* out,
    const char* key)
{
    if( out->comma[out->depth] )
        put(out, ",", 1);
    out->comma[out->depth] = 1;
    if( key )
    {
        put_escaped(out, key);
        put(out, ":", 1);
    }
}

void
ToriRSServer_DJsonObjBegin(
    struct ToriRSServerDJsonOut* out,
    const char* key)
{
    item(out, key);
    put(out, "{", 1);
    assert(out->depth + 1 < (int)sizeof(out->comma));
    out->comma[++out->depth] = 0;
}

void
ToriRSServer_DJsonObjEnd(struct ToriRSServerDJsonOut* out)
{
    assert(out->depth > 0);
    out->depth--;
    put(out, "}", 1);
}

void
ToriRSServer_DJsonArrBegin(
    struct ToriRSServerDJsonOut* out,
    const char* key)
{
    item(out, key);
    put(out, "[", 1);
    assert(out->depth + 1 < (int)sizeof(out->comma));
    out->comma[++out->depth] = 0;
}

void
ToriRSServer_DJsonArrEnd(struct ToriRSServerDJsonOut* out)
{
    assert(out->depth > 0);
    out->depth--;
    put(out, "]", 1);
}

void
ToriRSServer_DJsonStr(
    struct ToriRSServerDJsonOut* out,
    const char* key,
    const char* value)
{
    assert(value);
    item(out, key);
    put_escaped(out, value);
}

void
ToriRSServer_DJsonNum(
    struct ToriRSServerDJsonOut* out,
    const char* key,
    int64_t value)
{
    char text[32];
    int n = snprintf(text, sizeof(text), "%lld", (long long)value);

    item(out, key);
    put(out, text, (size_t)n);
}

void
ToriRSServer_DJsonBoolOut(
    struct ToriRSServerDJsonOut* out,
    const char* key,
    int value)
{
    item(out, key);
    if( value )
        put(out, "true", 4);
    else
        put(out, "false", 5);
}

void
ToriRSServer_DJsonRaw(
    struct ToriRSServerDJsonOut* out,
    const char* key,
    const char* json,
    size_t len)
{
    assert(json);
    item(out, key);
    put(out, json, len);
}
