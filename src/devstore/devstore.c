/*
 * The development store's public half (devstore.h): where a session's
 * generations are, what a folder holds, and the texts of the delta, the build
 * service's request and answer and the verifier's verdict. Plain C and libc:
 * whatever links the header links this. DevStore_HasTable (which reads the
 * overlay through rscache) is devstore_read.c; the writer, the build and
 * materialize are devstore_write.c.
 */
#include "mem/torirs_mem.h"
#include "devstore.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- small helpers -------------------------------------------------------- */

static void
ds_why(
    char* why,
    size_t why_size,
    const char* fmt,
    ...)
{
    va_list args;

    if( !why || why_size == 0 )
        return;
    va_start(args, fmt);
    vsnprintf(why, why_size, fmt, args);
    va_end(args);
}

static int
ds_file_exists(const char* path)
{
    FILE* f = fopen(path, "rb");

    if( !f )
        return 0;
    fclose(f);
    return 1;
}

/* The whole of a small text file, NUL-terminated; NULL when it does not read. */
static char*
ds_read_text(
    const char* path,
    size_t* out_size)
{
    FILE* f = fopen(path, "rb");
    char* text;
    long size;

    if( !f )
        return NULL;
    if( fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0 )
    {
        fclose(f);
        return NULL;
    }
    text = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
    assert(text);
    if( fread(text, 1, (size_t)size, f) != (size_t)size )
    {
        fclose(f);
        ToriMem_Free(ToriMem_ServerContent(), text);
        return NULL;
    }
    fclose(f);
    text[size] = '\0';
    if( out_size )
        *out_size = (size_t)size;
    return text;
}

/* A growable text. */
struct ds_text
{
    char* data;
    size_t size;
    size_t capacity;
};

static void
ds_text_add(
    struct ds_text* t,
    const char* fmt,
    ...)
{
    va_list args;
    int n;

    for( ;; )
    {
        size_t room = t->capacity - t->size;

        va_start(args, fmt);
        n = vsnprintf(t->data ? t->data + t->size : NULL, t->data ? room : 0, fmt, args);
        va_end(args);
        assert(n >= 0);
        if( t->data && (size_t)n < room )
        {
            t->size += (size_t)n;
            return;
        }
        t->capacity = (t->capacity + (size_t)n + 1) * 2;
        t->data = ToriMem_Realloc(ToriMem_ServerContent(), t->data, t->capacity);
        assert(t->data);
    }
}

static char*
ds_strdup(const char* s)
{
    size_t n = strlen(s) + 1;
    char* out = ToriMem_Alloc(ToriMem_ServerContent(), n);

    assert(out);
    memcpy(out, s, n);
    return out;
}

/* Lines of a text, one at a time: `*line` is NUL-terminated in a copy the
 * cursor owns (the source is not written). */
struct ds_lines
{
    const char* at;
    const char* end;
    char* line;
    size_t capacity;
};

static int
ds_next_line(struct ds_lines* c)
{
    const char* nl;
    const char* stop;
    size_t n;

    if( c->at >= c->end )
        return 0;
    nl = memchr(c->at, '\n', (size_t)(c->end - c->at));
    stop = nl ? nl : c->end;
    if( stop > c->at && stop[-1] == '\r' )
        stop--;
    n = (size_t)(stop - c->at);
    if( !c->line || n >= c->capacity )
    {
        c->capacity = n + 64;
        c->line = ToriMem_Realloc(ToriMem_ServerContent(), c->line, c->capacity);
        assert(c->line);
    }
    for( size_t i = 0; i < n; i++ )
        c->line[i] = c->at[i];
    c->line[n] = '\0';
    c->at = nl ? nl + 1 : c->end;
    return 1;
}

/* `line` starts with the word `key` and a space (or is exactly `key`):
 * the rest after the space, or NULL. */
static const char*
ds_after(
    const char* line,
    const char* key)
{
    size_t n = strlen(key);

    if( strncmp(line, key, n) != 0 )
        return NULL;
    if( line[n] == '\0' )
        return line + n;
    if( line[n] != ' ' )
        return NULL;
    return line + n + 1;
}

/* ---- where things are ----------------------------------------------------- */

int
DevStore_GenDir(
    const char* session_dir,
    uint32_t generation,
    char* out,
    size_t out_size)
{
    int n;

    assert(session_dir);
    assert(out);
    assert(generation != DEVSTORE_GEN_NONE);
    n = snprintf(out, out_size, "%s/%s/%s/%u", session_dir, DEVSTORE_DIR, DEVSTORE_GEN_DIR,
                 (unsigned)generation);
    return n >= 0 && (size_t)n < out_size;
}

int
DevStore_HalfDir(
    const char* session_dir,
    uint32_t generation,
    enum DevStore_Half half,
    char* out,
    size_t out_size)
{
    int n;

    assert(session_dir);
    assert(out);
    assert(generation != DEVSTORE_GEN_NONE);
    assert(half == DEVSTORE_HALF_CLIENT || half == DEVSTORE_HALF_SERVER);
    n = snprintf(out, out_size, "%s/%s/%s/%u/%s", session_dir, DEVSTORE_DIR, DEVSTORE_GEN_DIR,
                 (unsigned)generation, half == DEVSTORE_HALF_CLIENT ? "client" : "server");
    return n >= 0 && (size_t)n < out_size;
}

uint32_t
DevStore_Current(const char* session_dir)
{
    char path[1200];
    char* text;
    unsigned long n;
    char* end;

    assert(session_dir);
    snprintf(path, sizeof(path), "%s/%s/%s", session_dir, DEVSTORE_DIR, DEVSTORE_CURRENT_FILE);
    text = ds_read_text(path, NULL);
    if( !text )
        return DEVSTORE_GEN_NONE;
    n = strtoul(text, &end, 10);
    if( end == text || (*end != '\0' && *end != '\n' && *end != '\r') || n > 0xFFFFFFFFul )
        n = DEVSTORE_GEN_NONE;
    ToriMem_Free(ToriMem_ServerContent(), text);
    return (uint32_t)n;
}

int
DevStore_IsCacheDir(const char* dir)
{
    char path[1200];

    assert(dir);
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    if( ds_file_exists(path) )
        return 1;
    snprintf(path, sizeof(path), "%s/%s", dir, DEVSTORE_OVERLAY_FILE);
    return ds_file_exists(path);
}

/* The overlay file's first twelve bytes are its magic, its version and the
 * generation (devstore.h): read here without the reader, so the codec half
 * of the store links nothing but libc. DevStore_HasTable, which needs the
 * whole file, is devstore_read.c. */
uint32_t
DevStore_DirGeneration(const char* dir)
{
    char path[1200];
    uint8_t head[12];
    FILE* f;
    size_t got;

    assert(dir);
    snprintf(path, sizeof(path), "%s/%s", dir, DEVSTORE_OVERLAY_FILE);
    f = fopen(path, "rb");
    if( !f )
        return DEVSTORE_GEN_NONE;
    got = fread(head, 1, sizeof(head), f);
    fclose(f);
    if( got != sizeof(head) || memcmp(head, DEVSTORE_OVERLAY_MAGIC, 4) != 0 )
        return DEVSTORE_GEN_NONE;
    if( ((uint32_t)head[4] | ((uint32_t)head[5] << 8) | ((uint32_t)head[6] << 16) |
         ((uint32_t)head[7] << 24)) != DEVSTORE_OVERLAY_VERSION )
        return DEVSTORE_GEN_NONE;
    return (uint32_t)head[8] | ((uint32_t)head[9] << 8) | ((uint32_t)head[10] << 16) |
           ((uint32_t)head[11] << 24);
}

/* ---- the delta ------------------------------------------------------------ */

static int
ds_change_valid(char c)
{
    return c == DEVSTORE_ADDED || c == DEVSTORE_CHANGED || c == DEVSTORE_REMOVED;
}

#define DS_PUSH(array, count, capacity)                                                      \
    do                                                                                       \
    {                                                                                        \
        if( (count) == (capacity) )                                                          \
        {                                                                                    \
            (capacity) = (capacity) ? (capacity) * 2 : 16;                                   \
            (array) = ToriMem_Realloc(ToriMem_ServerContent(), (array),                      \
                                      (size_t)(capacity) * sizeof(*(array)));               \
            assert(array);                                                                   \
        }                                                                                    \
    } while( 0 )

void
DevStore_DeltaFree(struct DevStore_Delta* delta)
{
    if( !delta )
        return;
    for( int i = 0; i < delta->server_record_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), delta->server_records[i].name);
    for( int i = 0; i < delta->client_record_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), delta->client_records[i].name);
    for( int i = 0; i < delta->script_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), delta->scripts[i].name);
    for( int i = 0; i < delta->restart_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), delta->restart[i]);
    ToriMem_Free(ToriMem_ServerContent(), delta->client_groups);
    ToriMem_Free(ToriMem_ServerContent(), delta->server_groups);
    ToriMem_Free(ToriMem_ServerContent(), delta->client_records);
    ToriMem_Free(ToriMem_ServerContent(), delta->server_records);
    ToriMem_Free(ToriMem_ServerContent(), delta->scripts);
    ToriMem_Free(ToriMem_ServerContent(), delta->squares);
    ToriMem_Free(ToriMem_ServerContent(), delta->spawn_squares);
    ToriMem_Free(ToriMem_ServerContent(), delta->restart);
    memset(delta, 0, sizeof(*delta));
}

int
DevStore_DeltaEmpty(const struct DevStore_Delta* delta)
{
    assert(delta);
    return delta->client_group_count == 0 && delta->server_group_count == 0 &&
           delta->client_record_count == 0 && delta->server_record_count == 0 &&
           delta->script_count == 0 && delta->square_count == 0 &&
           delta->spawn_square_count == 0 && delta->restart_count == 0;
}

char*
DevStore_DeltaEncode(
    const struct DevStore_Delta* delta,
    size_t* out_size)
{
    struct ds_text t = { 0 };

    assert(delta);
    assert(out_size);
    ds_text_add(&t, "%s\ngeneration %u\nparent %u\n", DEVSTORE_DELTA_HEADER,
                (unsigned)delta->generation, (unsigned)delta->parent);
    for( int i = 0; i < delta->client_group_count; i++ )
        ds_text_add(&t, "client-group %d %d %c\n", delta->client_groups[i].index,
                    delta->client_groups[i].group, delta->client_groups[i].change);
    for( int i = 0; i < delta->server_group_count; i++ )
        ds_text_add(&t, "server-group %d %d %c\n", delta->server_groups[i].index,
                    delta->server_groups[i].group, delta->server_groups[i].change);
    for( int i = 0; i < delta->client_record_count; i++ )
        ds_text_add(&t, "client-record %d %d %c\n", delta->client_records[i].type,
                    delta->client_records[i].id, delta->client_records[i].change);
    for( int i = 0; i < delta->server_record_count; i++ )
    {
        const struct DevStore_DeltaRecord* r = &delta->server_records[i];

        if( r->name )
            ds_text_add(&t, "server-record %d %d %c %s\n", r->type, r->id, r->change, r->name);
        else
            ds_text_add(&t, "server-record %d %d %c\n", r->type, r->id, r->change);
    }
    for( int i = 0; i < delta->script_count; i++ )
        ds_text_add(&t, "script %d %c %s\n", delta->scripts[i].id, delta->scripts[i].change,
                    delta->scripts[i].name ? delta->scripts[i].name : "");
    for( int i = 0; i < delta->square_count; i++ )
        ds_text_add(&t, "square %d %d\n", delta->squares[i].x, delta->squares[i].z);
    for( int i = 0; i < delta->spawn_square_count; i++ )
        ds_text_add(&t, "spawns %d %d\n", delta->spawn_squares[i].x, delta->spawn_squares[i].z);
    for( int i = 0; i < delta->restart_count; i++ )
        ds_text_add(&t, "restart %s\n", delta->restart[i]);
    ds_text_add(&t, "end\n");
    *out_size = t.size;
    return t.data;
}

/* "<int> <int> <c>" -> the three; the rest (after one space) in *rest. */
static int
ds_parse_triple(
    const char* s,
    int* a,
    int* b,
    char* c,
    const char** rest)
{
    int consumed = 0;

    if( sscanf(s, "%d %d %c%n", a, b, c, &consumed) != 3 )
        return 0;
    if( !ds_change_valid(*c) )
        return 0;
    s += consumed;
    if( *s == ' ' )
        s++;
    else if( *s != '\0' )
        return 0;
    if( rest )
        *rest = s;
    else if( *s != '\0' )
        return 0;
    return 1;
}

int
DevStore_DeltaDecode(
    const char* text,
    size_t size,
    struct DevStore_Delta* out,
    char* why,
    size_t why_size)
{
    struct ds_lines c;
    int cap_cg = 0, cap_sg = 0, cap_cr = 0, cap_sr = 0, cap_sc = 0, cap_sq = 0, cap_sp = 0,
        cap_rs = 0;
    int seen_end = 0;
    int line_no = 0;
    int ok = 1;

    assert(text);
    assert(out);
    memset(out, 0, sizeof(*out));
    memset(&c, 0, sizeof(c));
    c.at = text;
    c.end = text + size;
    if( !ds_next_line(&c) || strcmp(c.line, DEVSTORE_DELTA_HEADER) != 0 )
    {
        ds_why(why, why_size, "not a delta (no \"%s\" line)", DEVSTORE_DELTA_HEADER);
        ToriMem_Free(ToriMem_ServerContent(), c.line);
        return 0;
    }
    line_no = 1;
    while( ok && !seen_end && ds_next_line(&c) )
    {
        const char* v;
        const char* rest = NULL;

        line_no++;
        if( strcmp(c.line, "end") == 0 )
            seen_end = 1;
        else if( (v = ds_after(c.line, "generation")) )
            ok = sscanf(v, "%u", &out->generation) == 1;
        else if( (v = ds_after(c.line, "parent")) )
            ok = sscanf(v, "%u", &out->parent) == 1;
        else if( (v = ds_after(c.line, "client-group")) || (v = ds_after(c.line, "server-group")) )
        {
            int server = c.line[0] == 's';
            struct DevStore_DeltaGroup g;

            ok = ds_parse_triple(v, &g.index, &g.group, &g.change, NULL);
            if( ok && server )
            {
                DS_PUSH(out->server_groups, out->server_group_count, cap_sg);
                out->server_groups[out->server_group_count++] = g;
            }
            else if( ok )
            {
                DS_PUSH(out->client_groups, out->client_group_count, cap_cg);
                out->client_groups[out->client_group_count++] = g;
            }
        }
        else if( (v = ds_after(c.line, "client-record")) )
        {
            struct DevStore_DeltaRecord r;

            memset(&r, 0, sizeof(r));
            ok = ds_parse_triple(v, &r.type, &r.id, &r.change, NULL);
            if( ok )
            {
                DS_PUSH(out->client_records, out->client_record_count, cap_cr);
                out->client_records[out->client_record_count++] = r;
            }
        }
        else if( (v = ds_after(c.line, "server-record")) )
        {
            struct DevStore_DeltaRecord r;

            memset(&r, 0, sizeof(r));
            ok = ds_parse_triple(v, &r.type, &r.id, &r.change, &rest);
            if( ok )
            {
                r.name = rest[0] ? ds_strdup(rest) : NULL;
                DS_PUSH(out->server_records, out->server_record_count, cap_sr);
                out->server_records[out->server_record_count++] = r;
            }
        }
        else if( (v = ds_after(c.line, "script")) )
        {
            struct DevStore_DeltaScript s;
            int consumed = 0;

            ok = sscanf(v, "%d %c%n", &s.id, &s.change, &consumed) == 2 &&
                 ds_change_valid(s.change) && (v[consumed] == ' ' || v[consumed] == '\0');
            if( ok )
            {
                s.name = ds_strdup(v[consumed] == ' ' ? v + consumed + 1 : "");
                DS_PUSH(out->scripts, out->script_count, cap_sc);
                out->scripts[out->script_count++] = s;
            }
        }
        else if( (v = ds_after(c.line, "square")) || (v = ds_after(c.line, "spawns")) )
        {
            int spawns = c.line[1] == 'p';
            struct DevStore_DeltaSquare q;
            int consumed = 0;

            ok = sscanf(v, "%d %d%n", &q.x, &q.z, &consumed) == 2 && v[consumed] == '\0';
            if( ok && spawns )
            {
                DS_PUSH(out->spawn_squares, out->spawn_square_count, cap_sp);
                out->spawn_squares[out->spawn_square_count++] = q;
            }
            else if( ok )
            {
                DS_PUSH(out->squares, out->square_count, cap_sq);
                out->squares[out->square_count++] = q;
            }
        }
        else if( (v = ds_after(c.line, "restart")) )
        {
            DS_PUSH(out->restart, out->restart_count, cap_rs);
            out->restart[out->restart_count++] = ds_strdup(v);
        }
        else
            ok = 0;
    }
    if( ok && !seen_end )
    {
        ds_why(why, why_size, "the delta has no \"end\" line (cut short)");
        DevStore_DeltaFree(out);
        ToriMem_Free(ToriMem_ServerContent(), c.line);
        return 0;
    }
    if( !ok )
    {
        ds_why(why, why_size, "line %d of the delta does not read: %s", line_no, c.line);
        DevStore_DeltaFree(out);
        ToriMem_Free(ToriMem_ServerContent(), c.line);
        return 0;
    }
    ToriMem_Free(ToriMem_ServerContent(), c.line);
    return 1;
}

int
DevStore_DeltaLoad(
    const char* session_dir,
    uint32_t generation,
    struct DevStore_Delta* out,
    char* why,
    size_t why_size)
{
    char path[1200];
    char* text;
    size_t size = 0;
    int ok;

    assert(session_dir);
    assert(out);
    memset(out, 0, sizeof(*out));
    if( !DevStore_GenDir(session_dir, generation, path, sizeof(path) - 16) )
    {
        ds_why(why, why_size, "the session path is too long");
        return 0;
    }
    strcat(path, "/" DEVSTORE_DELTA_FILE);
    text = ds_read_text(path, &size);
    if( !text )
    {
        ds_why(why, why_size, "%s does not read", path);
        return 0;
    }
    ok = DevStore_DeltaDecode(text, size, out, why, why_size);
    ToriMem_Free(ToriMem_ServerContent(), text);
    return ok;
}

/* ---- request, cancel and answer -------------------------------------------- */

char*
DevStore_RequestEncode(
    const struct DevStore_Request* request,
    size_t* out_size)
{
    struct ds_text t = { 0 };

    assert(request);
    assert(out_size);
    assert(request->scope == DEVSTORE_SCOPE_EVERYTHING || request->scope == DEVSTORE_SCOPE_SCRIPTS);
    assert((request->flags & ~DEVSTORE_REQUEST_FLAGS_KNOWN) == 0);
    ds_text_add(&t, "%s\nid %u\nscope %s\nflags %u\nsince %u\n", DEVSTORE_REQUEST_HEADER,
                (unsigned)request->id,
                request->scope == DEVSTORE_SCOPE_SCRIPTS ? "scripts" : "everything",
                (unsigned)request->flags, (unsigned)request->since);
    for( int i = 0; i < request->changed_count; i++ )
    {
        assert(request->changed[i]);
        assert(!strchr(request->changed[i], '\n'));
        ds_text_add(&t, "changed %s\n", request->changed[i]);
    }
    ds_text_add(&t, "end\n");
    *out_size = t.size;
    return t.data;
}

char*
DevStore_CancelEncode(
    uint32_t id,
    size_t* out_size)
{
    struct ds_text t = { 0 };

    assert(out_size);
    ds_text_add(&t, "%s\nid %u\nend\n", DEVSTORE_CANCEL_HEADER, (unsigned)id);
    *out_size = t.size;
    return t.data;
}

int
DevStore_RequestDecode(
    const char* text,
    size_t size,
    struct DevStore_Request* out,
    void** out_storage,
    char* why,
    size_t why_size)
{
    struct ds_lines c;
    char** paths = NULL;
    int count = 0;
    int capacity = 0;
    size_t bytes = 0;
    int seen_end = 0;
    int ok = 1;
    char* storage;
    char* at;

    assert(text);
    assert(out);
    assert(out_storage);
    memset(out, 0, sizeof(*out));
    *out_storage = NULL;
    memset(&c, 0, sizeof(c));
    c.at = text;
    c.end = text + size;
    if( !ds_next_line(&c) || strcmp(c.line, DEVSTORE_REQUEST_HEADER) != 0 )
    {
        ds_why(why, why_size, "not a request (no \"%s\" line)", DEVSTORE_REQUEST_HEADER);
        ToriMem_Free(ToriMem_ServerContent(), c.line);
        return 0;
    }
    while( ok && !seen_end && ds_next_line(&c) )
    {
        const char* v;

        if( strcmp(c.line, "end") == 0 )
            seen_end = 1;
        else if( (v = ds_after(c.line, "id")) )
            ok = sscanf(v, "%u", &out->id) == 1;
        else if( (v = ds_after(c.line, "scope")) )
        {
            if( strcmp(v, "everything") == 0 )
                out->scope = DEVSTORE_SCOPE_EVERYTHING;
            else if( strcmp(v, "scripts") == 0 )
                out->scope = DEVSTORE_SCOPE_SCRIPTS;
            else
                ok = 0;
        }
        else if( (v = ds_after(c.line, "flags")) )
            ok = sscanf(v, "%u", &out->flags) == 1 && (out->flags & ~DEVSTORE_REQUEST_FLAGS_KNOWN) == 0;
        else if( (v = ds_after(c.line, "since")) )
            ok = sscanf(v, "%u", &out->since) == 1;
        else if( (v = ds_after(c.line, "changed")) )
        {
            ok = v[0] != '\0';
            if( ok )
            {
                DS_PUSH(paths, count, capacity);
                paths[count++] = ds_strdup(v);
                bytes += strlen(v) + 1;
            }
        }
        else
            ok = 0;
    }
    if( ok && !seen_end )
    {
        ok = 0;
        ds_why(why, why_size, "the request has no \"end\" line");
    }
    else if( !ok )
        ds_why(why, why_size, "a request line does not read: %s", c.line);
    ToriMem_Free(ToriMem_ServerContent(), c.line);
    if( !ok )
    {
        for( int i = 0; i < count; i++ )
            ToriMem_Free(ToriMem_ServerContent(), paths[i]);
        ToriMem_Free(ToriMem_ServerContent(), paths);
        memset(out, 0, sizeof(*out));
        return 0;
    }
    /* One allocation: the pointer array, then the strings. */
    storage = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)(count + 1) * sizeof(char*) + bytes + 1);
    assert(storage);
    at = storage + (size_t)(count + 1) * sizeof(char*);
    for( int i = 0; i < count; i++ )
    {
        size_t n = strlen(paths[i]) + 1;

        memcpy(at, paths[i], n);
        ((char**)(void*)storage)[i] = at;
        at += n;
        ToriMem_Free(ToriMem_ServerContent(), paths[i]);
    }
    ToriMem_Free(ToriMem_ServerContent(), paths);
    out->changed_count = count;
    out->changed = (const char* const*)(void*)storage;
    *out_storage = storage;
    return 1;
}

static const char*
ds_outcome_word(enum DevStore_Outcome outcome)
{
    switch( outcome )
    {
    case DEVSTORE_BUILT:
        return "built";
    case DEVSTORE_NO_CHANGE:
        return "no-change";
    case DEVSTORE_FAILED:
        return "failed";
    case DEVSTORE_CANCELLED:
        return "cancelled";
    }
    assert(!"an answer's outcome");
    return "failed";
}

void
DevStore_AnswerFree(struct DevStore_Answer* answer)
{
    if( !answer )
        return;
    for( int i = 0; i < answer->row_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), answer->rows[i]);
    ToriMem_Free(ToriMem_ServerContent(), answer->rows);
    answer->rows = NULL;
    answer->row_count = 0;
}

char*
DevStore_AnswerEncode(
    const struct DevStore_Answer* answer,
    size_t* out_size)
{
    struct ds_text t = { 0 };

    assert(answer);
    assert(out_size);
    assert(!strchr(answer->message, '\n'));
    ds_text_add(&t, "%s\nid %u\noutcome %s\ngeneration %u\nparent %u\nms %u", DEVSTORE_ANSWER_HEADER,
                (unsigned)answer->id, ds_outcome_word(answer->outcome),
                (unsigned)answer->generation, (unsigned)answer->parent,
                (unsigned)answer->total_ms);
    for( int i = 0; i < DEVSTORE_STEP_COUNT; i++ )
        ds_text_add(&t, " %u", (unsigned)answer->step_ms[i]);
    ds_text_add(&t, "\nmessage %s\n", answer->message);
    for( int i = 0; i < answer->row_count; i++ )
    {
        assert(!strchr(answer->rows[i], '\n'));
        ds_text_add(&t, "row %s\n", answer->rows[i]);
    }
    ds_text_add(&t, "end\n");
    *out_size = t.size;
    return t.data;
}

int
DevStore_AnswerDecode(
    const char* text,
    size_t size,
    struct DevStore_Answer* out,
    char* why,
    size_t why_size)
{
    struct ds_lines c;
    int capacity = 0;
    int seen_end = 0;
    int seen_outcome = 0;
    int ok = 1;

    assert(text);
    assert(out);
    memset(out, 0, sizeof(*out));
    memset(&c, 0, sizeof(c));
    c.at = text;
    c.end = text + size;
    if( !ds_next_line(&c) || strcmp(c.line, DEVSTORE_ANSWER_HEADER) != 0 )
    {
        ds_why(why, why_size, "not an answer (no \"%s\" line)", DEVSTORE_ANSWER_HEADER);
        ToriMem_Free(ToriMem_ServerContent(), c.line);
        return 0;
    }
    while( ok && !seen_end && ds_next_line(&c) )
    {
        const char* v;

        if( strcmp(c.line, "end") == 0 )
            seen_end = 1;
        else if( (v = ds_after(c.line, "id")) )
            ok = sscanf(v, "%u", &out->id) == 1;
        else if( (v = ds_after(c.line, "outcome")) )
        {
            seen_outcome = 1;
            if( strcmp(v, "built") == 0 )
                out->outcome = DEVSTORE_BUILT;
            else if( strcmp(v, "no-change") == 0 )
                out->outcome = DEVSTORE_NO_CHANGE;
            else if( strcmp(v, "failed") == 0 )
                out->outcome = DEVSTORE_FAILED;
            else if( strcmp(v, "cancelled") == 0 )
                out->outcome = DEVSTORE_CANCELLED;
            else
                ok = 0;
        }
        else if( (v = ds_after(c.line, "generation")) )
            ok = sscanf(v, "%u", &out->generation) == 1;
        else if( (v = ds_after(c.line, "parent")) )
            ok = sscanf(v, "%u", &out->parent) == 1;
        else if( (v = ds_after(c.line, "ms")) )
        {
            int consumed = 0;

            ok = sscanf(v, "%u%n", &out->total_ms, &consumed) == 1;
            v += consumed;
            for( int i = 0; ok && i < DEVSTORE_STEP_COUNT; i++ )
            {
                ok = sscanf(v, " %u%n", &out->step_ms[i], &consumed) == 1;
                v += consumed;
            }
            ok = ok && *v == '\0';
        }
        else if( (v = ds_after(c.line, "message")) )
            snprintf(out->message, sizeof(out->message), "%s", v);
        else if( (v = ds_after(c.line, "row")) )
        {
            DS_PUSH(out->rows, out->row_count, capacity);
            out->rows[out->row_count++] = ds_strdup(v);
        }
        else
            ok = 0;
    }
    if( ok && (!seen_end || !seen_outcome) )
    {
        ds_why(why, why_size, "the answer has no %s", seen_end ? "outcome" : "\"end\" line");
        ok = 0;
    }
    else if( !ok )
        ds_why(why, why_size, "an answer line does not read: %s", c.line);
    ToriMem_Free(ToriMem_ServerContent(), c.line);
    if( !ok )
        DevStore_AnswerFree(out);
    return ok;
}

/* ---- the verdict ------------------------------------------------------------ */

enum DevStore_Verdict
DevStore_VerifyLoad(
    const char* session_dir,
    uint32_t generation,
    char* first_row,
    size_t first_row_size)
{
    char path[1200];
    char* text;
    size_t size = 0;
    struct ds_lines c;
    enum DevStore_Verdict verdict = DEVSTORE_VERIFY_PENDING;
    int seen_end = 0;
    int have_row = 0;

    assert(session_dir);
    if( first_row && first_row_size )
        first_row[0] = '\0';
    if( !DevStore_GenDir(session_dir, generation, path, sizeof(path) - 16) )
        return DEVSTORE_VERIFY_PENDING;
    strcat(path, "/" DEVSTORE_VERIFY_FILE);
    text = ds_read_text(path, &size);
    if( !text )
        return DEVSTORE_VERIFY_PENDING;
    memset(&c, 0, sizeof(c));
    c.at = text;
    c.end = text + size;
    if( ds_next_line(&c) && strcmp(c.line, DEVSTORE_VERIFY_HEADER) == 0 )
    {
        while( !seen_end && ds_next_line(&c) )
        {
            const char* v;

            if( strcmp(c.line, "end") == 0 )
                seen_end = 1;
            else if( (v = ds_after(c.line, "verdict")) )
            {
                if( strcmp(v, "ok") == 0 )
                    verdict = DEVSTORE_VERIFY_OK;
                else if( strcmp(v, "mismatch") == 0 )
                    verdict = DEVSTORE_VERIFY_MISMATCH;
                else
                    verdict = DEVSTORE_VERIFY_FAILED;
            }
            else if( (v = ds_after(c.line, "row")) && !have_row )
            {
                have_row = 1;
                if( first_row && first_row_size )
                    snprintf(first_row, first_row_size, "%s", v);
            }
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), c.line);
    ToriMem_Free(ToriMem_ServerContent(), text);
    /* A verdict being written is not a verdict yet. */
    return seen_end ? verdict : DEVSTORE_VERIFY_PENDING;
}
