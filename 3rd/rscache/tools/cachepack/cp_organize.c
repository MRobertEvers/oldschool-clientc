#include "cp_organize.h"

#include "cp_exact.h"
#include "cp_merge.h"
#include "cp_text.h"
#include "cp_unpack.h"
#include "cp_walk.h"
#include "dat2disk.h"
#include "filelist.h"
#include "rscache_register.h"
#include "tool_posix_compat.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/*
 * How `cachepack organize` keeps what is not a key line (cp_organize.h):
 *
 *   - a comment run directly above a key line belongs to that key of the
 *     record (written above the record's line for that key; a `param=` or
 *     `data=` line is told apart by its sub-key);
 *   - a comment run directly below a record's last line, followed by a blank
 *     line or the end of the file, is the record's END comment;
 *   - every other comment run after the first block header belongs to the
 *     next record header as its LEAD comment (written directly above it), or,
 *     when no header follows, to the file (its trailer);
 *   - before the first header, the runs a blank line follows are the FILE
 *     header (they stay with the file; reported if the file is deleted); the
 *     run directly above the first header is that record's lead;
 *   - a key line's trailing `// comment` stays on the line when that line is
 *     the one the record keeps, and otherwise becomes a comment above the key.
 *
 * Each comment is kept once per record and place: the same text attached to
 * the same place by two files is written once, the second reported. A record
 * whose home is the dump (`_unpack` holds no comment) has its comments
 * reported. Written that way, a second run reads every comment back to the
 * same place: organize is idempotent.
 */

#define ORG_MAX_FILES CP_PACK_MAX_SOURCES

enum
{
    ATT_LEAD = 0,
    ATT_KEY,
    ATT_END,
};

struct Att
{
    int record;
    int kind;
    char* slot; /* ATT_KEY: the key, or `param=<name>` / `data=<column>` */
    char* text;
    const char* file;
    int line;
    int dup; /* reported as a duplicate, not written */
};

struct OrgFile
{
    const char* path; /* the walk's (the merge's origin pointer) */
    const char* rel;  /* from the content root */
    int index;        /* in found[] */
    int rank;
    int cache;        /* the export or the dump: the cache's own records */
    char* text;
    char** lines;
    int line_count;
    unsigned char* won; /* per line: written as a record's kept line */
    char** names;       /* its blocks in file order */
    int name_count;
    char** header;      /* the file header lines (comment runs, blanks) */
    int header_count;
    char** trailer;
    int trailer_count;
    int header_at;      /* first header line, for reporting */
    struct CP_ConfigFile parsed; /* kept for a cache file only */
    int kept_records;   /* records whose home it is after organize */
};

struct OrgRecord
{
    const char* home; /* "_unpack" or a path from the content root */
    const char* source;
    int to_unpack;
    int cache_file;  /* index into files of its cache block, or -1 */
    int cache_block; /* index into that file's parsed blocks */
    int written;
};

struct Resolved
{
    char** keys; /* "type\tname" */
    char** homes;
    char** sources;
    int count;
    int capacity;
    int* slots;
    unsigned mask;
};

struct Report
{
    FILE* lines;
    FILE* missed;
    FILE* errors;
    long errors_count;
    long written_files;
    long new_files;
    long deleted_files;
};

static struct Report g_report;

/* `--effective`: "type\tname\tfield" -> its lines (`key=value`, joined by
 * '\n'), and why. Loaded once per run (cp_organize_run). */
static struct Resolved g_effective;
static const char* const k_policy_names[] = { "unset", "standard", "keep", "effective" };

static unsigned
str_hash(const char* s)
{
    unsigned h = 2166136261u;

    while( *s )
    {
        h ^= (unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

static void
org_error(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(g_report.errors, fmt, ap);
    va_end(ap);
    fputc('\n', g_report.errors);
    if( g_report.errors_count < 20 )
    {
        va_start(ap, fmt);
        fprintf(stderr, "cachepack: organize: ");
        vfprintf(stderr, fmt, ap);
        fputc('\n', stderr);
        va_end(ap);
    }
    g_report.errors_count++;
}

/* One line not written, and why. */
static void
report_line(
    const char* file,
    int line,
    const char* why,
    const char* detail)
{
    fprintf(g_report.lines, "%s:%d\t%s\t%s\n", file, line, why, detail ? detail : "");
}

/* ---- the resolved table ---------------------------------------------------- */

static int
resolved_find(
    const struct Resolved* r,
    const char* key)
{
    if( !r->slots )
        return -1;
    for( unsigned at = str_hash(key) & r->mask; r->slots[at]; at = (at + 1u) & r->mask )
    {
        if( strcmp(r->keys[r->slots[at] - 1], key) == 0 )
            return r->slots[at] - 1;
    }
    return -1;
}

static void
resolved_add(
    struct Resolved* r,
    const char* key,
    const char* home,
    const char* source)
{
    if( r->count == r->capacity )
    {
        r->capacity = r->capacity ? r->capacity * 2 : 4096;
        r->keys = realloc(r->keys, (size_t)r->capacity * sizeof(char*));
        r->homes = realloc(r->homes, (size_t)r->capacity * sizeof(char*));
        r->sources = realloc(r->sources, (size_t)r->capacity * sizeof(char*));
        assert(r->keys);
        assert(r->homes);
        assert(r->sources);
    }
    r->keys[r->count] = strdup(key);
    r->homes[r->count] = strdup(home);
    r->sources[r->count] = strdup(source);
    assert(r->keys[r->count]);
    assert(r->homes[r->count]);
    assert(r->sources[r->count]);
    r->count++;
    if( !r->slots || (unsigned)r->count * 2u > r->mask + 1u )
    {
        unsigned capacity = r->slots ? (r->mask + 1u) * 2u : 8192u;

        free(r->slots);
        r->slots = calloc(capacity, sizeof(int));
        assert(r->slots);
        r->mask = capacity - 1u;
        for( int i = 0; i < r->count; i++ )
        {
            unsigned at = str_hash(r->keys[i]) & r->mask;

            while( r->slots[at] )
                at = (at + 1u) & r->mask;
            r->slots[at] = i + 1;
        }
        return;
    }
    {
        unsigned at = str_hash(key) & r->mask;

        while( r->slots[at] )
            at = (at + 1u) & r->mask;
        r->slots[at] = r->count;
    }
}

static int
resolved_load(
    struct Resolved* r,
    const char* path)
{
    FILE* in = fopen(path, "rb");
    char line[4096];
    int n = 0;

    memset(r, 0, sizeof(*r));
    if( !in )
    {
        fprintf(stderr, "cachepack: organize: --resolved %s: %s\n", path, strerror(errno));
        return 0;
    }
    while( fgets(line, sizeof(line), in) )
    {
        char* f[5];
        char* p = line;
        int k = 0;
        char key[512];

        n++;
        line[strcspn(line, "\r\n")] = '\0';
        if( n == 1 || !line[0] )
            continue;
        while( k < 5 )
        {
            f[k++] = p;
            p = strchr(p, '\t');
            if( !p )
                break;
            *p++ = '\0';
        }
        if( k != 5 )
        {
            fprintf(stderr, "cachepack: organize: %s:%d: not `type id name home source`\n", path, n);
            fclose(in);
            return 0;
        }
        snprintf(key, sizeof(key), "%s\t%s", f[0], f[2]);
        if( resolved_find(r, key) >= 0 )
        {
            fprintf(stderr, "cachepack: organize: %s:%d: %s [%s] is resolved twice\n", path, n, f[0],
                    f[2]);
            fclose(in);
            return 0;
        }
        resolved_add(r, key, f[3], f[4]);
    }
    fclose(in);
    return 1;
}

/* `type name field line why`, one row per line; a field's rows join in order. */
static int
effective_load(
    struct Resolved* r,
    const char* path)
{
    FILE* in = fopen(path, "rb");
    char line[4096];
    int n = 0;

    memset(r, 0, sizeof(*r));
    if( !in )
    {
        fprintf(stderr, "cachepack: organize: --effective %s: %s\n", path, strerror(errno));
        return 0;
    }
    while( fgets(line, sizeof(line), in) )
    {
        char* f[5];
        char* p = line;
        int k = 0;
        char key[700];
        int at;

        n++;
        line[strcspn(line, "\r\n")] = '\0';
        if( n == 1 || !line[0] )
            continue;
        while( k < 5 )
        {
            f[k++] = p;
            p = strchr(p, '\t');
            if( !p )
                break;
            *p++ = '\0';
        }
        if( k != 5 || !strchr(f[3], '=') )
        {
            fprintf(stderr, "cachepack: organize: %s:%d: not `type name field key=value why`\n", path, n);
            fclose(in);
            return 0;
        }
        snprintf(key, sizeof(key), "%s\t%s\t%s", f[0], f[1], f[2]);
        at = resolved_find(r, key);
        if( at >= 0 )
        {
            size_t size = strlen(r->homes[at]) + strlen(f[3]) + 2;
            char* joined = malloc(size);

            assert(joined);
            snprintf(joined, size, "%s\n%s", r->homes[at], f[3]);
            free(r->homes[at]);
            r->homes[at] = joined;
            continue;
        }
        resolved_add(r, key, f[3], f[4]);
    }
    fclose(in);
    return 1;
}

static void
resolved_free(struct Resolved* r)
{
    for( int i = 0; i < r->count; i++ )
    {
        free(r->keys[i]);
        free(r->homes[i]);
        free(r->sources[i]);
    }
    free(r->keys);
    free(r->homes);
    free(r->sources);
    free(r->slots);
    memset(r, 0, sizeof(*r));
}

/* ---- text helpers ------------------------------------------------------------ */

static const char*
skip_blank(const char* s)
{
    while( *s == ' ' || *s == '\t' )
        s++;
    return s;
}

static int
line_is_comment(const char* s)
{
    s = skip_blank(s);
    return (s[0] == '/' && s[1] == '/') || s[0] == ';' || s[0] == '#';
}

static int
line_is_blank(const char* s)
{
    return *skip_blank(s) == '\0';
}

/* `[name]`: the name into out. */
static int
line_header(
    const char* s,
    char* out,
    size_t out_size)
{
    size_t n;

    s = skip_blank(s);
    if( s[0] != '[' )
        return 0;
    n = strlen(s);
    while( n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t') )
        n--;
    if( n < 3 || s[n - 1] != ']' || n - 2 >= out_size )
        return 0;
    memcpy(out, s + 1, n - 2);
    out[n - 2] = '\0';
    return 1;
}

/* The trailing `// comment` of a key line (the reader's cut), or NULL. */
static const char*
line_trailing_comment(const char* s)
{
    const char* eq = strchr(s, '=');

    if( !eq )
        return NULL;
    for( const char* c = eq + 1; *c; c++ )
    {
        if( *c == '\\' && c[1] )
        {
            c++;
            continue;
        }
        if( c[0] == '/' && c[1] == '/' )
            return c;
    }
    return NULL;
}

/* The place a key line takes: its key, or `param=<name>` / `data=<column>`. */
static void
slot_of(
    const char* key,
    const char* value,
    char* out,
    size_t out_size)
{
    if( strcmp(key, "param") == 0 || strcmp(key, "server_param") == 0 || strcmp(key, "data") == 0 )
    {
        size_t n = strcspn(value, ",");

        /* `server_param=<p>` is param <p> for the server: one slot with `param=<p>`. */
        snprintf(out, out_size, "%s=%.*s", strcmp(key, "data") == 0 ? "data" : "param", (int)n, value);
    }
    else
        snprintf(out, out_size, "%s", key);
}

static int
read_lines(
    struct OrgFile* f)
{
    FILE* in = fopen(f->path, "rb");
    long size;
    int capacity = 0;

    if( !in )
    {
        fprintf(stderr, "cachepack: organize: %s: %s\n", f->path, strerror(errno));
        return 0;
    }
    fseek(in, 0, SEEK_END);
    size = ftell(in);
    fseek(in, 0, SEEK_SET);
    f->text = malloc((size_t)size + 1);
    assert(f->text);
    if( fread(f->text, 1, (size_t)size, in) != (size_t)size )
    {
        fclose(in);
        return 0;
    }
    fclose(in);
    f->text[size] = '\0';
    for( char* p = f->text; *p; )
    {
        char* nl = strchr(p, '\n');

        if( f->line_count == capacity )
        {
            capacity = capacity ? capacity * 2 : 256;
            f->lines = realloc(f->lines, (size_t)capacity * sizeof(char*));
            assert(f->lines);
        }
        f->lines[f->line_count++] = p;
        if( !nl )
            break;
        *nl = '\0';
        if( nl > p && nl[-1] == '\r' )
            nl[-1] = '\0';
        p = nl + 1;
    }
    f->won = calloc((size_t)f->line_count + 2, 1);
    assert(f->won);
    return 1;
}

static void
push_str(
    char*** list,
    int* count,
    const char* s)
{
    *list = realloc(*list, (size_t)(*count + 1) * sizeof(char*));
    assert(*list);
    (*list)[*count] = strdup(s);
    assert((*list)[*count]);
    (*count)++;
}

/* ---- the per-type pass --------------------------------------------------------- */

struct OrgType
{
    struct CP_Ctx* ctx;
    enum CP_TypeId type_id;
    const struct CP_Type* type;
    const struct RSCache_Register* fields;
    const struct CP_OrganizeOptions* opts;
    const struct Resolved* resolved;
    struct OrgFile* files;
    int file_count;
    struct CP_MergeSet merged;
    struct OrgRecord* records;
    struct Att* atts;
    int att_count;
    int att_capacity;
    char rev_root[256]; /* "server/scripts/<rev>/" */
    /* the counts the summary prints */
    long to_home, to_unpack, missed_filled, missed_kept, parked, comments_written,
        comments_reported, lines_superseded, lines_restated, lines_replaced;
};

static void
att_add(
    struct OrgType* T,
    int record,
    int kind,
    const char* slot,
    const char* text,
    const struct OrgFile* f,
    int line)
{
    struct Att* a;

    if( T->att_count == T->att_capacity )
    {
        T->att_capacity = T->att_capacity ? T->att_capacity * 2 : 1024;
        T->atts = realloc(T->atts, (size_t)T->att_capacity * sizeof(*T->atts));
        assert(T->atts);
    }
    a = &T->atts[T->att_count++];
    memset(a, 0, sizeof(*a));
    a->record = record;
    a->kind = kind;
    a->slot = slot ? strdup(slot) : NULL;
    a->text = strdup(text);
    assert(a->text);
    a->file = f->rel;
    a->line = line;
}

static int
record_index(
    const struct OrgType* T,
    const char* name)
{
    const struct CP_MergedRecord* rec = cp_merge_find(&T->merged, name);

    return rec ? (int)(rec - T->merged.records) : -1;
}

/* Comments, the file header and trailer of one revision file (the rules at
 * the top of this file). */
static void
scan_file(
    struct OrgType* T,
    struct OrgFile* f)
{
    int cur = -1;
    int seen_header = 0;
    int i = 0;
    int* pending = NULL; /* comment lines waiting for the next header */
    int pending_count = 0;
    int lead_start = -1;

    f->header_at = -1;
    while( i < f->line_count )
    {
        const char* s = f->lines[i];
        char name[512];

        if( line_header(s, name, sizeof(name)) )
        {
            int r = record_index(T, name);

            if( !seen_header )
            {
                int end = lead_start >= 0 ? lead_start : i;

                f->header_at = i;
                while( end > 0 && line_is_blank(f->lines[end - 1]) )
                    end--;
                for( int k = 0; k < end; k++ )
                    push_str(&f->header, &f->header_count, f->lines[k]);
            }
            seen_header = 1;
            push_str(&f->names, &f->name_count, name);
            for( int k = 0; k < pending_count; k++ )
                att_add(T, r, ATT_LEAD, NULL, f->lines[pending[k]], f, pending[k] + 1);
            pending_count = 0;
            lead_start = -1;
            cur = r;
            i++;
            continue;
        }
        if( line_is_blank(s) || !line_is_comment(s) )
        {
            /* A key line: its trailing comment, when the line is not kept, is
             * attached in account_lines (it needs the merge's answer). */
            i++;
            continue;
        }
        /* A comment run: what is around it decides where it goes. */
        {
            int start = i;
            int before_blank = start == 0 || line_is_blank(f->lines[start - 1]);
            int end = start;
            const char* after;
            char after_name[512];

            while( end < f->line_count && line_is_comment(f->lines[end]) )
                end++;
            after = end < f->line_count ? f->lines[end] : NULL;
            if( after && !line_is_blank(after) && !line_header(after, after_name, sizeof(after_name)) )
            {
                /* Above a key line. */
                char key[256];
                char slot[512];
                const char* eq = strchr(after, '=');
                const char* k0 = skip_blank(after);

                if( cur < 0 || !eq )
                {
                    for( int k = start; k < end; k++ )
                        report_line(f->rel, k + 1, "comment above a line outside any record", NULL);
                    i = end;
                    continue;
                }
                snprintf(key, sizeof(key), "%.*s", (int)(eq - k0), k0);
                slot_of(key, eq + 1, slot, sizeof(slot));
                for( int k = start; k < end; k++ )
                    att_add(T, cur, ATT_KEY, slot, f->lines[k], f, k + 1);
            }
            else if( after && !line_is_blank(after) )
            {
                /* Directly above a header: its lead. */
                if( !seen_header && lead_start < 0 && pending_count == 0 )
                    lead_start = start;
                for( int k = start; k < end; k++ )
                {
                    pending = realloc(pending, (size_t)(pending_count + 1) * sizeof(int));
                    assert(pending);
                    pending[pending_count++] = k;
                }
            }
            else if( cur >= 0 && !before_blank && pending_count == 0 )
            {
                for( int k = start; k < end; k++ )
                    att_add(T, cur, ATT_END, NULL, f->lines[k], f, k + 1);
            }
            else if( !seen_header )
            {
                /* The file's header: kept with the file (copied above). */
            }
            else
            {
                for( int k = start; k < end; k++ )
                {
                    pending = realloc(pending, (size_t)(pending_count + 1) * sizeof(int));
                    assert(pending);
                    pending[pending_count++] = k;
                }
            }
            i = end;
        }
    }
    if( !seen_header )
    {
        int end = f->line_count;

        while( end > 0 && line_is_blank(f->lines[end - 1]) )
            end--;
        for( int k = 0; k < end; k++ )
            push_str(&f->header, &f->header_count, f->lines[k]);
    }
    for( int k = 0; k < pending_count; k++ )
        push_str(&f->trailer, &f->trailer_count, f->lines[pending[k]]);
    free(pending);
}

/* The merged line a source key line's statement ended as, or -1. */
static int
merged_line_for(
    const struct CP_MergedRecord* rec,
    const char* slot)
{
    char have[512];

    for( int l = 0; l < rec->count; l++ )
    {
        slot_of(rec->lines[l].key, rec->lines[l].value, have, sizeof(have));
        if( strcmp(have, slot) == 0 )
            return l;
    }
    return -1;
}

/* Every key line of every revision file: kept (the merge's line), or reported
 * with why; a dropped line's trailing comment becomes a comment above its key. */
static void
account_lines(
    struct OrgType* T,
    struct OrgFile* f)
{
    int cur = -1;

    for( int i = 0; i < f->line_count; i++ )
    {
        const char* s = f->lines[i];
        char name[512];
        const char* eq;
        const struct CP_MergedRecord* rec;
        char key[256];
        char slot[512];
        char value[2048];
        const char* k0;
        const char* cut;
        int at;

        if( line_header(s, name, sizeof(name)) )
        {
            cur = record_index(T, name);
            continue;
        }
        if( line_is_blank(s) || line_is_comment(s) )
            continue;
        eq = strchr(s, '=');
        if( cur < 0 || !eq )
        {
            if( f->won[i + 1] )
                continue;
            report_line(f->rel, i + 1, "a line outside any record", s);
            continue;
        }
        rec = &T->merged.records[cur];
        k0 = skip_blank(s);
        snprintf(key, sizeof(key), "%.*s", (int)(eq - k0), k0);
        cut = line_trailing_comment(s);
        snprintf(value, sizeof(value), "%.*s", (int)(cut ? cut - (eq + 1) : (long)strlen(eq + 1)), eq + 1);
        {
            size_t n = strlen(value);

            while( n > 0 && (value[n - 1] == ' ' || value[n - 1] == '\t') )
                value[--n] = '\0';
        }
        slot_of(key, value, slot, sizeof(slot));
        if( cut )
            att_add(T, cur, ATT_KEY, slot, cut, f, i + 1);
        if( f->won[i + 1] )
            continue;
        at = merged_line_for(rec, slot);
        if( at >= 0 && strcmp(rec->lines[at].value, value) == 0 )
        {
            char where[1400];

            snprintf(where, sizeof(where), "[%s] %s: the same value is kept from %s:%d", rec->debugname,
                     slot, rec->lines[at].origin + strlen(T->ctx->srcdir) + 1, rec->lines[at].line_no);
            report_line(f->rel, i + 1, "restated", where);
            T->lines_restated++;
        }
        else
        {
            char where[1400];

            if( at >= 0 )
                snprintf(where, sizeof(where), "[%s] %s=%s: the merge keeps %s from %s:%d", rec->debugname,
                         slot, value, rec->lines[at].value,
                         rec->lines[at].origin + strlen(T->ctx->srcdir) + 1, rec->lines[at].line_no);
            else
                snprintf(where, sizeof(where), "[%s] %s=%s: the merge keeps no line for it",
                         rec->debugname, slot, value);
            report_line(f->rel, i + 1, "superseded", where);
            T->lines_superseded++;
        }
    }
}

/* ---- what one record becomes --------------------------------------------------- */

struct Line
{
    char* key;
    char* value;
    const char* origin; /* NULL: written by organize (a default, a standard value) */
    int line_no;
};

struct Block
{
    struct Line* lines;
    int count;
    int capacity;
};

static void
block_push(
    struct Block* b,
    const char* key,
    const char* value,
    const char* origin,
    int line_no,
    int at)
{
    if( b->count == b->capacity )
    {
        b->capacity = b->capacity ? b->capacity * 2 : 64;
        b->lines = realloc(b->lines, (size_t)b->capacity * sizeof(*b->lines));
        assert(b->lines);
    }
    if( at < 0 || at > b->count )
        at = b->count;
    memmove(&b->lines[at + 1], &b->lines[at], (size_t)(b->count - at) * sizeof(*b->lines));
    b->lines[at].key = strdup(key);
    b->lines[at].value = strdup(value);
    assert(b->lines[at].key);
    assert(b->lines[at].value);
    b->lines[at].origin = origin;
    b->lines[at].line_no = line_no;
    b->count++;
}

static void
block_free(struct Block* b)
{
    for( int i = 0; i < b->count; i++ )
    {
        free(b->lines[i].key);
        free(b->lines[i].value);
    }
    free(b->lines);
    memset(b, 0, sizeof(*b));
}

/* Is register field `field` stated by a line spelled `key` (`patrol3` states an
 * indexed `patrol`)? */
static int
field_line(
    const struct RSCache_RegisterField* field,
    const char* key)
{
    size_t stem = strlen(field->name);
    const char* d;

    if( strcmp(key, field->name) == 0 )
        return 1;
    if( field->text != RSCACHE_REGISTER_TEXT_INDEXED || strncmp(key, field->name, stem) != 0 )
        return 0;
    d = key + stem;
    if( *d < '0' || *d > '9' )
        return 0;
    while( *d >= '0' && *d <= '9' )
        d++;
    return *d == '\0';
}

static int
is_server_key_line(
    struct OrgType* T,
    const char* key)
{
    const struct RSCache_RegisterField* field = cp_register_find_line(T->fields, key);

    return field && cp_keys_is_server_key(T->ctx, T->type, field);
}

/* The table line's param name (`param=<name>,...`), into out; 0 when not a param. */
static int
table_param(
    const char* line,
    char* out,
    size_t out_size)
{
    size_t n;

    if( strncmp(line, "param=", 6) != 0 )
        return 0;
    n = strcspn(line + 6, ",");
    snprintf(out, out_size, "%.*s", (int)n, line + 6);
    return 1;
}

static int
block_has_param(
    const struct Block* b,
    const char* name)
{
    size_t n = strlen(name);

    for( int i = 0; i < b->count; i++ )
    {
        if( strcmp(b->lines[i].key, "param") == 0 && strncmp(b->lines[i].value, name, n) == 0 &&
            b->lines[i].value[n] == ',' )
            return 1;
    }
    return 0;
}

struct MissingUser
{
    struct Block* block;
};

static void
missing_add(
    void* user,
    const char* key,
    const char* marker)
{
    struct MissingUser* u = user;

    block_push(u->block, key, marker, NULL, 0, -1);
}

/*
 * `--missed=effective`: the lines tools/organize_apply.py effective gave the
 * record's field (`field` is the table's key, `param:<name>` for a param), or
 * NULL after reporting the error: a missed field with no effective value is
 * never written as the table's, nor left absent.
 */
static const char*
effective_lines(
    struct OrgType* T,
    const struct CP_MergedRecord* rec,
    const char* field)
{
    char key[700];
    int at;

    snprintf(key, sizeof(key), "%s\t%s\t%s", T->type->name, rec->debugname, field);
    at = resolved_find(&g_effective, key);
    if( at < 0 )
    {
        org_error("%s [%s]: --missed=effective: no effective value for %s (run tools/organize_apply.py "
                  "effective on this tree and the checker's dump of its build)",
                  T->type->name, rec->debugname, field);
        return NULL;
    }
    return g_effective.homes[at];
}

/* The next line of `lines` ('\n'-joined `key=value`) into key/value; the
 * rest after it, or NULL at the end. */
static const char*
effective_next(
    const char* lines,
    char* key,
    size_t key_size,
    char* value,
    size_t value_size)
{
    const char* end = strchr(lines, '\n');
    size_t n = end ? (size_t)(end - lines) : strlen(lines);
    const char* eq = memchr(lines, '=', n);

    assert(eq);
    snprintf(key, key_size, "%.*s", (int)(eq - lines), lines);
    snprintf(value, value_size, "%.*s", (int)(n - (size_t)(eq - lines) - 1), eq + 1);
    return end ? end + 1 : NULL;
}

/*
 * A home block: the merged lines, then (by --missed) the table's value, or the
 * engine's effective one, for a server field the record leaves unstated, then
 * `key=default` for every key still unstated. Returns how many server fields
 * the record left unstated that the table states (0: not missed);
 * `fields_out` names them.
 */
static int
home_block(
    struct OrgType* T,
    const struct CP_MergedRecord* rec,
    struct Block* b,
    char* fields_out,
    size_t fields_size)
{
    const struct CP_Lines* table = cp_unpack_server_table(T->ctx, T->type_id);
    int missed = 0;
    struct CP_Config view;
    struct MissingUser user;

    fields_out[0] = '\0';
    for( int l = 0; l < rec->count; l++ )
        block_push(b, rec->lines[l].key, rec->lines[l].value, rec->lines[l].origin, rec->lines[l].line_no, -1);
    for( int t = 0; table && t < table->count; t++ )
    {
        const char* line = table->lines[t];
        const char* eq = strchr(line, '=');
        char name[128];
        size_t used = strlen(fields_out);

        assert(eq);
        if( table_param(line, name, sizeof(name)) )
        {
            int last = -1;
            int marker = -1;

            const char* value = eq + 1;
            char pkey[128];
            char pvalue[512];

            if( block_has_param(b, name) )
                continue;
            missed++;
            snprintf(fields_out + used, fields_size - used, "%sparam:%s", used ? "," : "", name);
            if( T->opts->missed == CP_ORGANIZE_MISSED_EFFECTIVE )
            {
                char field[160];
                const char* lines;

                snprintf(field, sizeof(field), "param:%s", name);
                lines = effective_lines(T, rec, field);
                if( !lines )
                    continue;
                effective_next(lines, pkey, sizeof(pkey), pvalue, sizeof(pvalue));
                if( strcmp(pkey, "param") != 0 || strncmp(pvalue, name, strlen(name)) != 0 ||
                    pvalue[strlen(name)] != ',' )
                {
                    org_error("%s [%s]: --effective gives %s the line `%s=%s`", T->type->name, rec->debugname,
                              field, pkey, pvalue);
                    continue;
                }
                value = pvalue;
            }
            else if( T->opts->missed != CP_ORGANIZE_MISSED_STANDARD )
                continue;
            for( int i = 0; i < b->count; i++ )
            {
                if( strcmp(b->lines[i].key, "param") == 0 )
                {
                    last = i;
                    if( cp_value_is_default(b->lines[i].value) )
                        marker = i;
                }
            }
            if( marker >= 0 )
            {
                free(b->lines[marker].value);
                b->lines[marker].value = strdup(value);
                assert(b->lines[marker].value);
                b->lines[marker].origin = NULL;
            }
            else
                block_push(b, "param", value, NULL, 0, last >= 0 ? last + 1 : -1);
            continue;
        }
        {
            char key[128];
            int found = -1;
            int stated = 0;

            const struct RSCache_RegisterField* field;

            snprintf(key, sizeof(key), "%.*s", (int)(eq - line), line);
            field = cp_register_find(T->fields, key);
            /* A list or indexed field is stated by any of its lines
             * (`stock=`, `patrol3=`, `levelrequire1=`). */
            for( int i = 0; i < b->count; i++ )
            {
                if( !(field ? field_line(field, b->lines[i].key) : strcmp(b->lines[i].key, key) == 0) )
                    continue;
                if( found < 0 )
                    found = i;
                if( !cp_value_is_default(b->lines[i].value) )
                    stated = 1;
            }
            if( stated || cp_value_is_default(eq + 1) )
                continue;
            missed++;
            snprintf(fields_out + used, fields_size - used, "%s%s", used ? "," : "", key);
            if( T->opts->missed == CP_ORGANIZE_MISSED_EFFECTIVE )
            {
                /* The field's lines in order: the first takes the place of its
                 * `key=default` line (or goes last), the rest follow it. */
                const char* lines = effective_lines(T, rec, key);
                int at = found;
                int first = 1;

                while( lines )
                {
                    char lkey[128];
                    char lvalue[512];

                    lines = effective_next(lines, lkey, sizeof(lkey), lvalue, sizeof(lvalue));
                    if( !(field ? field_line(field, lkey) : strcmp(lkey, key) == 0) )
                    {
                        org_error("%s [%s]: --effective gives %s the line `%s=%s`", T->type->name,
                                  rec->debugname, key, lkey, lvalue);
                        break;
                    }
                    if( first && at >= 0 )
                    {
                        free(b->lines[at].key);
                        free(b->lines[at].value);
                        b->lines[at].key = strdup(lkey);
                        b->lines[at].value = strdup(lvalue);
                        assert(b->lines[at].key);
                        assert(b->lines[at].value);
                        b->lines[at].origin = NULL;
                    }
                    else if( at >= 0 )
                        block_push(b, lkey, lvalue, NULL, 0, ++at);
                    else
                        block_push(b, lkey, lvalue, NULL, 0, -1);
                    first = 0;
                }
                continue;
            }
            if( T->opts->missed != CP_ORGANIZE_MISSED_STANDARD )
                continue;
            if( found >= 0 )
            {
                free(b->lines[found].value);
                b->lines[found].value = strdup(eq + 1);
                assert(b->lines[found].value);
                b->lines[found].origin = NULL;
            }
            else
                block_push(b, key, eq + 1, NULL, 0, -1);
        }
    }
    /* Every key stated: `key=default` (or `empty`) for what is still missing. */
    view.debugname = rec->debugname;
    view.count = b->count;
    view.capacity = b->count;
    view.lines = calloc((size_t)b->count + 1, sizeof(*view.lines));
    assert(view.lines);
    for( int i = 0; i < b->count; i++ )
    {
        view.lines[i].key = b->lines[i].key;
        view.lines[i].value = b->lines[i].value;
    }
    user.block = b;
    cp_keys_missing(T->ctx, T->type, T->fields, &view, missing_add, &user);
    free(view.lines);
    return missed;
}

static int
cmp_str(
    const void* a,
    const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/*
 * The dump block of a record the cache holds (cp_unpack_dump_block, so it is
 * the bytes `cachepack unpack` writes), into `out`; and whether it says what
 * the merged record says. A block already in the dump file is its own dump
 * block. 1 equal, 0 different (`why` says the first difference), -1 no block.
 */
static int
dump_block(
    struct OrgType* T,
    const struct CP_MergedRecord* rec,
    const struct OrgRecord* r,
    struct CP_Lines* out,
    char* why,
    size_t why_size)
{
    const struct OrgFile* f;
    const struct CP_Config* c;
    char** a;
    char** m;
    int a_count, m_count;
    int same = 1;

    cp_lines_init(out);
    why[0] = '\0';
    if( r->cache_file < 0 )
        return -1;
    f = &T->files[r->cache_file];
    c = &f->parsed.configs[r->cache_block];
    for( int l = 0; l < c->count; l++ )
    {
        /* The export states every server field `key=default`: the table's
         * values replace them. A dump block is already the dump's. */
        if( strstr(f->rel, "/_unpack/") == NULL && is_server_key_line(T, c->lines[l].key) )
            continue;
        cp_lines_addf(out, "%s=%s", c->lines[l].key, c->lines[l].value);
    }
    if( strstr(f->rel, "/_unpack/") == NULL && !cp_unpack_dump_block(T->ctx, T->type_id, rec->debugname, out) )
    {
        snprintf(why, why_size, "its dump block does not state every field");
        return 0;
    }
    /* A server field stated `default` says what its absence says (a revision
     * whose records state no server key, `server_keys = optional`): neither
     * side's counts. */
    {
        int na = 0, nm = 0;

        a = malloc((size_t)(out->count + 1) * sizeof(char*));
        m = malloc((size_t)(rec->count + 1) * sizeof(char*));
        assert(a);
        assert(m);
        for( int i = 0; i < out->count; i++ )
        {
            const char* eq = strchr(out->lines[i], '=');
            char key[128];

            snprintf(key, sizeof(key), "%.*s", eq ? (int)(eq - out->lines[i]) : 0, out->lines[i]);
            if( eq && cp_value_is_default(eq + 1) && is_server_key_line(T, key) )
                continue;
            a[na++] = out->lines[i];
        }
        for( int i = 0; i < rec->count; i++ )
        {
            size_t n = strlen(rec->lines[i].key) + strlen(rec->lines[i].value) + 2;

            if( cp_value_is_default(rec->lines[i].value) && is_server_key_line(T, rec->lines[i].key) )
                continue;
            m[nm] = malloc(n);
            assert(m[nm]);
            snprintf(m[nm], n, "%s=%s", rec->lines[i].key, rec->lines[i].value);
            nm++;
        }
        a_count = na;
        m_count = nm;
    }
    if( a_count != m_count )
        same = 0;
    qsort(a, (size_t)a_count, sizeof(char*), cmp_str);
    qsort(m, (size_t)m_count, sizeof(char*), cmp_str);
    {
        int i = 0, j = 0;

        while( i < a_count || j < m_count )
        {
            int c2 = i >= a_count ? 1 : j >= m_count ? -1 : strcmp(a[i], m[j]);

            if( c2 == 0 )
            {
                i++;
                j++;
                continue;
            }
            same = 0;
            if( !why[0] )
                snprintf(why, why_size, "%s `%s`", c2 < 0 ? "the dump says" : "the record says",
                         c2 < 0 ? a[i] : m[j]);
            if( c2 < 0 )
                i++;
            else
                j++;
        }
    }
    for( int i = 0; i < m_count; i++ )
        free(m[i]);
    free(m);
    free(a);
    return same;
}

/* ---- writing ------------------------------------------------------------------------ */

struct OutFile
{
    char* rel;
    int* records; /* record indices, in writing order */
    int count;
    int capacity;
    int existing; /* index into T->files, or -1 */
    int unpack;
    int parked;
    int* parked_lines; /* parked: per record, the merged line the server value is */
};

static int
ensure_dirs(const char* path)
{
    char buf[1400];

    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
    {
        if( *p != '/' )
            continue;
        *p = '\0';
        if( tool_mkdir(buf) != 0 && errno != EEXIST )
            return 0;
        *p = '/';
    }
    return 1;
}

static void
out_path(
    const struct OrgType* T,
    const char* rel,
    char* out,
    size_t out_size)
{
    if( T->opts->dry_run )
        snprintf(out, out_size, "%s/tree/%s", T->opts->dry_run, rel);
    else
        snprintf(out, out_size, "%s/%s", T->ctx->srcdir, rel);
}

/* Per record, its attachment indices (so writing is linear). */
struct AttIndex
{
    int* first; /* per record: head of its list, -1 */
    int* next;  /* per attachment */
};

static void
write_record(
    struct OrgType* T,
    FILE* out,
    int record,
    const struct Block* b,
    const int* atts,
    int att_n,
    int* done)
{
    const struct CP_MergedRecord* rec = &T->merged.records[record];
    char slot[512];

    /* `atts` are this record's attachments (indices into T->atts). */
    for( int k = 0; k < att_n; k++ )
    {
        struct Att* at = &T->atts[atts[k]];

        if( at->kind == ATT_LEAD && !at->dup && !done[atts[k]] )
        {
            fprintf(out, "%s\n", at->text);
            done[atts[k]] = 1;
            T->comments_written++;
        }
    }
    fprintf(out, "[%s]\n", rec->debugname);
    for( int l = 0; l < b->count; l++ )
    {
        char line[8192];
        const char* trailing = NULL;

        slot_of(b->lines[l].key, b->lines[l].value, slot, sizeof(slot));
        for( int k = 0; k < att_n; k++ )
        {
            struct Att* at = &T->atts[atts[k]];

            if( at->kind != ATT_KEY || at->dup || done[atts[k]] || strcmp(at->slot, slot) != 0 )
                continue;
            /* The kept line's own trailing comment goes back on the line. */
            if( b->lines[l].origin && at->line == b->lines[l].line_no &&
                strcmp(at->file, b->lines[l].origin + strlen(T->ctx->srcdir) + 1) == 0 &&
                at->text[0] == '/' && at->text[1] == '/' )
            {
                trailing = at->text;
                done[atts[k]] = 1;
                T->comments_written++;
                continue;
            }
            fprintf(out, "%s\n", at->text);
            done[atts[k]] = 1;
            T->comments_written++;
        }
        snprintf(line, sizeof(line), "%s=%s", b->lines[l].key, b->lines[l].value);
        if( trailing )
            fprintf(out, "%s %s\n", line, trailing); /* a kept line: its value is as the file wrote it */
        else
            cp_line_write(out, line);
    }
    /* Key comments whose key the record no longer has, then the end comments. */
    for( int k = 0; k < att_n; k++ )
    {
        struct Att* at = &T->atts[atts[k]];

        if( (at->kind == ATT_KEY || at->kind == ATT_END) && !at->dup && !done[atts[k]] )
        {
            fprintf(out, "%s\n", at->text);
            done[atts[k]] = 1;
            T->comments_written++;
        }
    }
    fputc('\n', out);
}


/* ---- one type ----------------------------------------------------------------------- */

/* Output files, by path (a small string table). */
struct OutSet
{
    struct OutFile* files;
    int count;
    int capacity;
    int* slots;
    unsigned mask;
};

static struct OutFile*
outset_get(
    struct OutSet* set,
    const char* rel)
{
    unsigned at;

    if( set->slots )
    {
        for( at = str_hash(rel) & set->mask; set->slots[at]; at = (at + 1u) & set->mask )
        {
            if( strcmp(set->files[set->slots[at] - 1].rel, rel) == 0 )
                return &set->files[set->slots[at] - 1];
        }
    }
    if( set->count == set->capacity )
    {
        set->capacity = set->capacity ? set->capacity * 2 : 256;
        set->files = realloc(set->files, (size_t)set->capacity * sizeof(*set->files));
        assert(set->files);
    }
    memset(&set->files[set->count], 0, sizeof(set->files[0]));
    set->files[set->count].rel = strdup(rel);
    assert(set->files[set->count].rel);
    set->files[set->count].existing = -1;
    set->count++;
    if( !set->slots || (unsigned)set->count * 2u > set->mask + 1u )
    {
        unsigned capacity = set->slots ? (set->mask + 1u) * 2u : 1024u;

        free(set->slots);
        set->slots = calloc(capacity, sizeof(int));
        assert(set->slots);
        set->mask = capacity - 1u;
        for( int i = 0; i < set->count; i++ )
        {
            at = str_hash(set->files[i].rel) & set->mask;
            while( set->slots[at] )
                at = (at + 1u) & set->mask;
            set->slots[at] = i + 1;
        }
    }
    else
    {
        at = str_hash(rel) & set->mask;
        while( set->slots[at] )
            at = (at + 1u) & set->mask;
        set->slots[at] = set->count;
    }
    return &set->files[set->count - 1];
}

static void
outfile_add(
    struct OutFile* o,
    int record)
{
    if( o->count == o->capacity )
    {
        o->capacity = o->capacity ? o->capacity * 2 : 16;
        o->records = realloc(o->records, (size_t)o->capacity * sizeof(int));
        assert(o->records);
    }
    o->records[o->count++] = record;
}

/* Sort keys for writing order. */
static const long* g_sort_key;

static int
cmp_by_key(
    const void* a,
    const void* b)
{
    long x = g_sort_key[*(const int*)a];
    long y = g_sort_key[*(const int*)b];

    return x < y ? -1 : x > y;
}

/* The written paths of the whole run (staging, the lists). */
struct Written
{
    char** rel;
    int count;
    char** deleted;
    int deleted_count;
    char** per_type[CP_TYPE_COUNT]; /* the revision outputs of each type, for the lists */
    int per_type_count[CP_TYPE_COUNT];
    char** listed[CP_TYPE_COUNT]; /* the revision files each list named */
    int listed_count[CP_TYPE_COUNT];
};

static int
parked_entry(
    struct CP_Ctx* ctx,
    const char* type,
    const char* key,
    const char* record,
    const char** cache_value)
{
    char entry[512];
    const char* want = entry;
    char* const* found;

    if( !ctx->client_keys_on )
        return 0;
    snprintf(entry, sizeof(entry), "%s %s %s", type, key, record);
    found = bsearch(&want, ctx->client_keys, (size_t)ctx->client_key_count, sizeof(*ctx->client_keys),
                    cmp_str);
    if( !found )
        return 0;
    *cache_value = ctx->client_key_values[found - ctx->client_keys];
    return 1;
}

static void
parked_path(
    const char* home,
    const char* type,
    char* out,
    size_t out_size)
{
    size_t n = strlen(home) - strlen(type) - 1;

    snprintf(out, out_size, "%.*s.parked.%s", (int)n, home, type);
}

static int
organize_type(
    struct CP_Ctx* ctx,
    const struct CP_OrganizeOptions* opts,
    const struct Resolved* resolved,
    enum CP_TypeId type_id,
    struct Written* written)
{
    static const char* found[ORG_MAX_FILES];
    struct OrgType T;
    int found_count;
    char cfg_prefix[1200], srv_prefix[1200];
    size_t src_length = strlen(ctx->srcdir);
    struct OutSet outs;
    int ok = 1;
    int* att_first = NULL;
    int* att_next = NULL;
    int* done = NULL;
    long* sort_key = NULL;

    memset(&T, 0, sizeof(T));
    memset(&outs, 0, sizeof(outs));
    T.ctx = ctx;
    T.type_id = type_id;
    T.type = cp_type(type_id);
    T.opts = opts;
    T.resolved = resolved;
    if( T.type->flags & CP_TYPE_NO_ENCODER )
        return 1;
    T.fields = cp_ctx_fields(ctx, type_id);
    snprintf(T.rev_root, sizeof(T.rev_root), "server/scripts/%s/", ctx->rev_name);
    snprintf(cfg_prefix, sizeof(cfg_prefix), "%s/configs/%s/", ctx->srcdir, ctx->rev_name);
    snprintf(srv_prefix, sizeof(srv_prefix), "%s/server/scripts/%s/", ctx->srcdir, ctx->rev_name);

    found_count = cp_walk_find(&ctx->walk, T.type->name, found, ORG_MAX_FILES);
    T.files = calloc((size_t)found_count + 1, sizeof(*T.files));
    assert(T.files);
    for( int i = 0; i < found_count; i++ )
    {
        struct OrgFile* f;
        char cache_a[256], cache_b[256];

        if( strncmp(found[i], cfg_prefix, strlen(cfg_prefix)) != 0 &&
            strncmp(found[i], srv_prefix, strlen(srv_prefix)) != 0 )
            continue; /* the world's own: not the revision's, kept as it is */
        f = &T.files[T.file_count++];
        f->path = found[i];
        f->rel = found[i] + src_length + 1;
        f->index = i;
        f->rank = cp_merge_rank_for(i, found[i]);
        snprintf(cache_a, sizeof(cache_a), "configs/%s/all.%s", ctx->rev_name, T.type->name);
        snprintf(cache_b, sizeof(cache_b), "server/scripts/%s/_unpack/all.%s", ctx->rev_name, T.type->name);
        f->cache = strcmp(f->rel, cache_a) == 0 || strcmp(f->rel, cache_b) == 0;
        push_str(&written->listed[type_id], &written->listed_count[type_id], f->rel);
    }
    if( T.file_count == 0 )
    {
        free(T.files);
        return 1;
    }

    /* The merge, exactly as the build's (cp_pack.c pack_type): the same files
     * at the same ranks in the same order. */
    T.merged.keys = T.type->keys;
    T.merged.fields = T.fields;
    for( int i = 0; i < T.file_count && ok; i++ )
    {
        struct OrgFile* f = &T.files[i];

        if( !cp_config_file_load(&f->parsed, f->path) || !read_lines(f) )
        {
            org_error("%s does not load", f->rel);
            ok = 0;
            break;
        }
        if( !cp_merge_add(&T.merged, &f->parsed, f->rank, f->path) )
        {
            org_error("%s: the merge refuses it (above), as the build would", f->rel);
            ok = 0;
        }
        if( !f->cache )
            cp_config_file_free(&f->parsed);
    }
    if( !ok )
        goto done;

    T.records = calloc((size_t)T.merged.count + 1, sizeof(*T.records));
    assert(T.records);
    for( int r = 0; r < T.merged.count; r++ )
        T.records[r].cache_file = -1;
    for( int i = 0; i < T.file_count; i++ )
    {
        struct OrgFile* f = &T.files[i];

        if( !f->cache )
            continue;
        for( int b = 0; b < f->parsed.count; b++ )
        {
            int r = record_index(&T, f->parsed.configs[b].debugname);

            if( r >= 0 && T.records[r].cache_file < 0 )
            {
                T.records[r].cache_file = i;
                T.records[r].cache_block = b;
            }
        }
    }
    /* The lines the merge kept. */
    for( int r = 0; r < T.merged.count; r++ )
    {
        const struct CP_MergedRecord* rec = &T.merged.records[r];

        for( int l = 0; l < rec->count; l++ )
        {
            for( int i = 0; i < T.file_count; i++ )
            {
                if( T.files[i].path == rec->lines[l].origin )
                {
                    if( rec->lines[l].line_no > 0 && rec->lines[l].line_no <= T.files[i].line_count )
                        T.files[i].won[rec->lines[l].line_no] = 1;
                    break;
                }
            }
        }
    }
    for( int i = 0; i < T.file_count; i++ )
    {
        scan_file(&T, &T.files[i]);
        account_lines(&T, &T.files[i]);
    }
    /* Each comment once per record and place. */
    att_first = malloc(((size_t)T.merged.count + 1) * sizeof(int));
    att_next = malloc(((size_t)T.att_count + 1) * sizeof(int));
    assert(att_first);
    assert(att_next);
    for( int r = 0; r < T.merged.count; r++ )
        att_first[r] = -1;
    for( int a = T.att_count - 1; a >= 0; a-- )
    {
        if( T.atts[a].record < 0 )
        {
            report_line(T.atts[a].file, T.atts[a].line, "comment of a block the merge does not know", NULL);
            att_next[a] = -1;
            continue;
        }
        att_next[a] = att_first[T.atts[a].record];
        att_first[T.atts[a].record] = a;
    }
    for( int r = 0; r < T.merged.count; r++ )
    {
        for( int a = att_first[r]; a >= 0; a = att_next[a] )
        {
            for( int b = att_next[a]; b >= 0; b = att_next[b] )
            {
                struct Att* x = &T.atts[a];
                struct Att* y = &T.atts[b];

                if( y->dup || x->dup || x->kind != y->kind || strcmp(x->text, y->text) != 0 ||
                    (x->slot && strcmp(x->slot, y->slot) != 0) )
                    continue;
                y->dup = 1;
                {
                    char why[1200];

                    snprintf(why, sizeof(why), "the same comment is kept from %s:%d", x->file, x->line);
                    report_line(y->file, y->line, "comment kept once", why);
                    T.comments_reported++;
                }
            }
        }
    }

    /* Where each record goes. */
    for( int r = 0; r < T.merged.count && ok; r++ )
    {
        const struct CP_MergedRecord* rec = &T.merged.records[r];
        struct OrgRecord* R = &T.records[r];
        char key[600];
        int at;

        snprintf(key, sizeof(key), "%s\t%s", T.type->name, rec->debugname);
        at = resolved_find(resolved, key);
        if( at < 0 )
        {
            org_error("%s [%s]: not in the resolved table (run tools/organize_apply.py resolve)", T.type->name,
                      rec->debugname);
            continue;
        }
        R->home = resolved->homes[at];
        R->source = resolved->sources[at];
        R->to_unpack = strcmp(R->home, "_unpack") == 0;
        if( R->to_unpack && !opts->allow_unpack )
        {
            org_error("%s [%s]: resolved to _unpack: the dump is the cache's raw dump, which git does not "
                      "keep; give it a home (tools/organize_apply.py resolve), or pass --allow-unpack for "
                      "a mapping in progress",
                      T.type->name, rec->debugname);
            continue;
        }
        /* `--missed=standard`: a record the fallback homed only because its
         * fields were absent takes the table's values like every other, and
         * so stays in the dump when nothing else sets it apart. */
        if( !R->to_unpack && opts->allow_unpack &&
            (opts->missed == CP_ORGANIZE_MISSED_STANDARD || opts->missed == CP_ORGANIZE_MISSED_EFFECTIVE) &&
            strcmp(R->source, "fallback:absent") == 0 && R->cache_file >= 0 )
            R->to_unpack = 2;
        if( R->to_unpack )
        {
            struct CP_Lines D;
            char why[600];
            int same = dump_block(&T, rec, R, &D, why, sizeof(why));

            if( same < 0 )
            {
                org_error("%s [%s]: resolved to _unpack, but the cache holds no such record (only the "
                          "cache's records are in the dump)",
                          T.type->name, rec->debugname);
                cp_lines_free(&D);
                continue;
            }
            if( !same )
            {
                /* Different from the dump: the table's values for absent fields
                 * explain it (a missed record) or the record needs a home. */
                struct Block b;
                char fields[1024];
                int missed;
                int explained = 0;

                memset(&b, 0, sizeof(b));
                {
                    /* Under effective, the dump explains the record only when
                     * the engine's own values ARE the table's (its block then
                     * equals the dump block); otherwise the table's. */
                    struct CP_OrganizeOptions o = *T.opts;

                    if( o.missed != CP_ORGANIZE_MISSED_EFFECTIVE )
                        o.missed = CP_ORGANIZE_MISSED_STANDARD;
                    T.opts = &o;
                    missed = home_block(&T, rec, &b, fields, sizeof(fields));
                    T.opts = opts;
                }
                if( missed )
                {
                    char** x = malloc(((size_t)b.count + 1) * sizeof(char*));
                    char** y = malloc(((size_t)D.count + 1) * sizeof(char*));

                    assert(x);
                    assert(y);
                    int nx = 0, ny = 0;

                    for( int i = 0; i < b.count; i++ )
                    {
                        size_t n = strlen(b.lines[i].key) + strlen(b.lines[i].value) + 2;

                        if( cp_value_is_default(b.lines[i].value) && is_server_key_line(&T, b.lines[i].key) )
                            continue;
                        x[nx] = malloc(n);
                        assert(x[nx]);
                        snprintf(x[nx], n, "%s=%s", b.lines[i].key, b.lines[i].value);
                        nx++;
                    }
                    for( int i = 0; i < D.count; i++ )
                    {
                        const char* eq = strchr(D.lines[i], '=');
                        char key[128];

                        snprintf(key, sizeof(key), "%.*s", eq ? (int)(eq - D.lines[i]) : 0, D.lines[i]);
                        if( eq && cp_value_is_default(eq + 1) && is_server_key_line(&T, key) )
                            continue;
                        y[ny++] = D.lines[i];
                    }
                    qsort(x, (size_t)nx, sizeof(char*), cmp_str);
                    qsort(y, (size_t)ny, sizeof(char*), cmp_str);
                    explained = nx == ny;
                    for( int i = 0; explained && i < nx; i++ )
                        explained = strcmp(x[i], y[i]) == 0;
                    for( int i = 0; i < nx; i++ )
                        free(x[i]);
                    free(x);
                    free(y);
                }
                block_free(&b);
                if( explained && (opts->missed == CP_ORGANIZE_MISSED_STANDARD ||
                                  opts->missed == CP_ORGANIZE_MISSED_EFFECTIVE) )
                {
                    T.missed_filled++;
                    fprintf(g_report.missed, "%s\t%s\t_unpack\t%s\t%s\n", T.type->name, rec->debugname,
                            k_policy_names[opts->missed], fields);
                }
                else if( R->to_unpack == 2 )
                    R->to_unpack = 0; /* its fallback home, then */
                else if( explained )
                {
                    org_error("%s [%s]: resolved to _unpack, but under --missed=keep it states absent "
                              "fields (%s) and the dump states every one: it needs a home",
                              T.type->name, rec->debugname, fields);
                    cp_lines_free(&D);
                    continue;
                }
                else
                {
                    org_error("%s [%s]: resolved to _unpack, but it carries data the dump does not: %s",
                              T.type->name, rec->debugname, why);
                    cp_lines_free(&D);
                    continue;
                }
            }
            cp_lines_free(&D);
        }
        if( R->to_unpack )
        {
            char rel[300];

            snprintf(rel, sizeof(rel), "server/scripts/%s/_unpack/all.%s", ctx->rev_name, T.type->name);
            outfile_add(outset_get(&outs, rel), r);
            outset_get(&outs, rel)->unpack = 1;
            T.to_unpack++;
            continue;
        }
        if( strncmp(R->home, T.rev_root, strlen(T.rev_root)) != 0 || strlen(R->home) < strlen(T.type->name) + 2 ||
            strcmp(R->home + strlen(R->home) - strlen(T.type->name), T.type->name) != 0 ||
            R->home[strlen(R->home) - strlen(T.type->name) - 1] != '.' || strstr(R->home, "/_unpack/") ||
            strstr(R->home, ".parked.") )
        {
            org_error("%s [%s]: home %s is not a .%s file of server/scripts/%s/", T.type->name, rec->debugname,
                      R->home, T.type->name, ctx->rev_name);
            continue;
        }
        outfile_add(outset_get(&outs, R->home), r);
        T.to_home++;
    }
    /* Each output: its records in order, then written (staged). */
    for( int i = 0; i < T.file_count; i++ )
    {
        struct OutFile* o = NULL;

        for( int k = 0; k < outs.count && !o; k++ )
        {
            if( strcmp(outs.files[k].rel, T.files[i].rel) == 0 )
                o = &outs.files[k];
        }
        if( o )
            o->existing = i;
    }
    sort_key = malloc(((size_t)T.merged.count + 1) * sizeof(long));
    assert(sort_key);
    done = calloc((size_t)T.att_count + 1, sizeof(int));
    assert(done);
    for( int k = 0; ok && k < outs.count; k++ )
    {
        struct OutFile* o = &outs.files[k];
        char path[1600];
        FILE* out;

        if( o->parked )
            continue;
        if( o->unpack )
        {
            for( int j = 0; j < o->count; j++ )
            {
                int id = cp_name_find(ctx, type_id, T.merged.records[o->records[j]].debugname);

                sort_key[o->records[j]] = id < 0 ? (1L << 40) + o->records[j] : id;
            }
        }
        else
        {
            for( int j = 0; j < o->count; j++ )
                sort_key[o->records[j]] = (1L << 40) + o->records[j];
            if( o->existing >= 0 )
            {
                const struct OrgFile* f = &T.files[o->existing];

                for( int n = 0; n < f->name_count; n++ )
                {
                    int r = record_index(&T, f->names[n]);

                    if( r >= 0 && sort_key[r] >= (1L << 40) && T.records[r].home &&
                        strcmp(T.records[r].home, o->rel) == 0 && !T.records[r].to_unpack )
                        sort_key[r] = n;
                }
            }
        }
        g_sort_key = sort_key;
        qsort(o->records, (size_t)o->count, sizeof(int), cmp_by_key);
        out_path(&T, o->rel, path, sizeof(path));
        if( !ensure_dirs(path) || !(out = fopen(path, "wb")) )
        {
            org_error("cannot write %s: %s", path, strerror(errno));
            ok = 0;
            break;
        }
        push_str(&written->rel, &written->count, o->rel);
        push_str(&written->per_type[type_id], &written->per_type_count[type_id], o->rel);
        g_report.written_files++;
        if( o->unpack )
        {
            for( int j = 0; j < o->count; j++ )
            {
                const struct CP_MergedRecord* rec = &T.merged.records[o->records[j]];
                struct CP_Lines D;
                char why[600];
                int same = dump_block(&T, rec, &T.records[o->records[j]], &D, why, sizeof(why));

                (void)same;
                cp_lines_write(&D, rec->debugname, out);
                cp_lines_free(&D);
                for( int a = att_first[o->records[j]]; a >= 0; a = att_next[a] )
                {
                    if( T.atts[a].dup )
                        continue;
                    report_line(T.atts[a].file, T.atts[a].line, "comment of a record whose home is the dump",
                                T.atts[a].text);
                    T.comments_reported++;
                }
            }
        }
        else
        {
            struct OutFile* parked = NULL;
            char parked_rel[1200];

            if( o->existing >= 0 && T.files[o->existing].header_count )
            {
                const struct OrgFile* f = &T.files[o->existing];

                for( int h = 0; h < f->header_count; h++ )
                    fprintf(out, "%s\n", f->header[h]);
                fputc('\n', out);
            }
            else if( o->existing < 0 )
            {
                const char* folder = o->rel + strlen(T.rev_root);
                const char* cut = strstr(folder, "/configs/");

                fprintf(out, "// The %s records of %.*s (%s).\n\n", T.type->name,
                        cut ? (int)(cut - folder) : (int)strlen(folder), folder, ctx->rev_name);
                g_report.new_files++;
            }
            parked_path(o->rel, T.type->name, parked_rel, sizeof(parked_rel));
            for( int j = 0; j < o->count; j++ )
            {
                int r = o->records[j];
                const struct CP_MergedRecord* rec = &T.merged.records[r];
                struct Block b;
                char fields[1024];
                int missed;
                int list[4096];
                int list_n = 0;

                memset(&b, 0, sizeof(b));
                missed = home_block(&T, rec, &b, fields, sizeof(fields));
                if( missed )
                {
                    if( opts->missed == CP_ORGANIZE_MISSED_KEEP )
                        T.missed_kept++;
                    else
                        T.missed_filled++;
                    fprintf(g_report.missed, "%s\t%s\t%s\t%s\t%s\n", T.type->name, rec->debugname, o->rel,
                            k_policy_names[opts->missed], fields);
                }
                /* A parked contradiction: the cache's value here, the server's
                 * in the parked file. */
                for( int l = 0; l < b.count; l++ )
                {
                    const char* cache_value;

                    if( !parked_entry(ctx, T.type->name, b.lines[l].key, rec->debugname, &cache_value) ||
                        strcmp(cache_value, b.lines[l].value) == 0 )
                        continue;
                    if( !parked )
                    {
                        parked = outset_get(&outs, parked_rel);
                        parked->parked = 1;
                        o = &outs.files[k]; /* outset_get may move the table */
                    }
                    outfile_add(parked, r);
                    parked->parked_lines = realloc(parked->parked_lines, (size_t)parked->count * sizeof(int));
                    assert(parked->parked_lines);
                    parked->parked_lines[parked->count - 1] = l;
                    T.parked++;
                    free(b.lines[l].value);
                    b.lines[l].value = strdup(cache_value);
                    assert(b.lines[l].value);
                    b.lines[l].origin = NULL;
                }
                for( int a = att_first[r]; a >= 0 && list_n < 4096; a = att_next[a] )
                    list[list_n++] = a;
                write_record(&T, out, r, &b, list, list_n, done);
                block_free(&b);
                T.records[r].written = 1;
            }
            if( o->existing >= 0 )
            {
                const struct OrgFile* f = &T.files[o->existing];

                for( int h = 0; h < f->trailer_count; h++ )
                    fprintf(out, "%s\n", f->trailer[h]);
            }
        }
        if( fclose(out) != 0 )
        {
            org_error("cannot write %s", path);
            ok = 0;
        }
    }
    /* The parked files (made above, after their homes). */
    for( int k = 0; ok && k < outs.count; k++ )
    {
        struct OutFile* o = &outs.files[k];
        char path[1600];
        FILE* out;

        if( !o->parked )
            continue;
        out_path(&T, o->rel, path, sizeof(path));
        if( !ensure_dirs(path) || !(out = fopen(path, "wb")) )
        {
            org_error("cannot write %s", path);
            ok = 0;
            break;
        }
        push_str(&written->rel, &written->count, o->rel);
        push_str(&written->per_type[type_id], &written->per_type_count[type_id], o->rel);
        g_report.written_files++;
        fprintf(out, "// PARKED (pack/%s/server_client_keys.txt): the server's value of a client key\n"
                     "// the owner has not ruled on, over the home block's (the cache's) value.\n\n",
                ctx->rev_name);
        for( int j = 0; j < o->count; )
        {
            int r = o->records[j];
            const struct CP_MergedRecord* rec = &T.merged.records[r];

            fprintf(out, "[%s]\n", rec->debugname);
            for( ; j < o->count && o->records[j] == r; j++ )
            {
                char line[4096];
                const struct CP_MergedLine* ml = NULL;
                const char* key = NULL;
                int at = o->parked_lines[j];
                struct Block b;
                char fields[1024];

                memset(&b, 0, sizeof(b));
                home_block(&T, rec, &b, fields, sizeof(fields));
                key = b.lines[at].key;
                (void)ml;
                snprintf(line, sizeof(line), "%s=%s", key, b.lines[at].value);
                cp_line_write(out, line);
                block_free(&b);
            }
            fputc('\n', out);
        }
        fclose(out);
    }

    /* Revision files left with no record: deleted, their own lines reported. */
    for( int i = 0; ok && i < T.file_count; i++ )
    {
        const struct OrgFile* f = &T.files[i];
        int kept = 0;

        for( int k = 0; k < outs.count && !kept; k++ )
            kept = strcmp(outs.files[k].rel, f->rel) == 0;
        if( kept )
            continue;
        push_str(&written->deleted, &written->deleted_count, f->rel);
        g_report.deleted_files++;
        for( int h = 0; h < f->header_count; h++ )
        {
            if( !line_is_blank(f->header[h]) )
                report_line(f->rel, h + 1, "header of a file organize deletes", f->header[h]);
        }
        for( int h = 0; h < f->trailer_count; h++ )
            report_line(f->rel, 0, "trailer of a file organize deletes", f->trailer[h]);
    }
    /* A home that exists but no list of the world names: never overwritten. */
    for( int k = 0; k < outs.count; k++ )
    {
        char path[1600];
        struct stat st;

        int listed = 0;

        for( int i = 0; i < T.file_count && !listed; i++ )
            listed = strcmp(T.files[i].rel, outs.files[k].rel) == 0;
        if( listed )
            continue;
        snprintf(path, sizeof(path), "%s/%s", ctx->srcdir, outs.files[k].rel);
        if( stat(path, &st) == 0 && !outs.files[k].unpack )
        {
            org_error("%s exists but no list of the world names it: organize would overwrite it", outs.files[k].rel);
            ok = 0;
        }
    }

    printf("  %-11s %6d record(s): %ld to homes, %ld in _unpack; %d file(s) read, %d written; missed %ld "
           "(%s); %ld parked line(s); comments %ld written, %ld reported; lines %ld superseded, %ld restated\n",
           T.type->name, T.merged.count, T.to_home, T.to_unpack, T.file_count, outs.count,
           T.missed_filled + T.missed_kept, opts->missed == CP_ORGANIZE_MISSED_KEEP ? "kept" : k_policy_names[opts->missed],
           T.parked, T.comments_written, T.comments_reported, T.lines_superseded, T.lines_restated);

done:
    free(sort_key);
    free(done);
    free(att_first);
    free(att_next);
    for( int k = 0; k < outs.count; k++ )
    {
        free(outs.files[k].rel);
        free(outs.files[k].records);
        free(outs.files[k].parked_lines);
    }
    free(outs.files);
    free(outs.slots);
    for( int a = 0; a < T.att_count; a++ )
    {
        free(T.atts[a].slot);
        free(T.atts[a].text);
    }
    free(T.atts);
    for( int i = 0; i < T.file_count; i++ )
    {
        struct OrgFile* f = &T.files[i];

        if( f->cache )
            cp_config_file_free(&f->parsed);
        free(f->text);
        free(f->lines);
        free(f->won);
        for( int n = 0; n < f->name_count; n++ )
            free(f->names[n]);
        free(f->names);
        for( int n = 0; n < f->header_count; n++ )
            free(f->header[n]);
        free(f->header);
        for( int n = 0; n < f->trailer_count; n++ )
            free(f->trailer[n]);
        free(f->trailer);
    }
    free(T.files);
    free(T.records);
    cp_merge_free(&T.merged);
    return ok;
}

/* ---- the world's lists ------------------------------------------------------------------ */

/* The world's name: the last component of its folder, either separator. */
static const char*
world_name(const char* world_dir)
{
    const char* slash = strrchr(world_dir, '/');
    const char* back = strrchr(world_dir, '\\');

    if( back && (!slash || back > slash) )
        slash = back;
    return slash ? slash + 1 : world_dir;
}

static int
in_list(
    char* const* list,
    int count,
    const char* s)
{
    for( int i = 0; i < count; i++ )
    {
        if( strcmp(list[i], s) == 0 )
            return 1;
    }
    return 0;
}

/* pack/<world>/<type>.packsources: its header comment, the world's own files
 * as they were, the revision's files organize wrote in place of the ones it
 * read; sorted, each once. */
static int
rewrite_list(
    struct CP_Ctx* ctx,
    const struct CP_OrganizeOptions* opts,
    enum CP_TypeId type_id,
    struct Written* written,
    const char* world)
{
    char rel[600], path[1600], src[1600];
    FILE* in;
    FILE* out;
    char line[2048];
    char** head = NULL;
    int head_count = 0;
    char** paths = NULL;
    int path_count = 0;
    int in_head = 1;

    snprintf(rel, sizeof(rel), "pack/%s/%s.packsources", world, cp_type(type_id)->name);
    snprintf(src, sizeof(src), "%s/%s", ctx->srcdir, rel);
    in = fopen(src, "rb");
    if( !in )
        return 1;
    while( fgets(line, sizeof(line), in) )
    {
        const char* s;

        line[strcspn(line, "\r\n")] = '\0';
        s = skip_blank(line);
        if( !*s || line_is_comment(s) )
        {
            if( in_head )
                push_str(&head, &head_count, line);
            continue;
        }
        in_head = 0;
        /* A revision file organize read is replaced by what it wrote. */
        if( in_list(written->listed[type_id], written->listed_count[type_id], s) )
            continue;
        push_str(&paths, &path_count, s);
    }
    fclose(in);
    for( int i = 0; i < written->per_type_count[type_id]; i++ )
    {
        if( !in_list(paths, path_count, written->per_type[type_id][i]) )
            push_str(&paths, &path_count, written->per_type[type_id][i]);
    }
    qsort(paths, (size_t)path_count, sizeof(char*), cmp_str);
    if( opts->dry_run )
        snprintf(path, sizeof(path), "%s/tree/%s", opts->dry_run, rel);
    else
        snprintf(path, sizeof(path), "%s", src);
    if( !ensure_dirs(path) || !(out = fopen(path, "wb")) )
    {
        org_error("cannot write %s", path);
        return 0;
    }
    for( int i = 0; i < head_count; i++ )
        fprintf(out, "%s\n", head[i]);
    for( int i = 0; i < path_count; i++ )
        fprintf(out, "%s\n", paths[i]);
    fclose(out);
    push_str(&written->rel, &written->count, rel);
    for( int i = 0; i < head_count; i++ )
        free(head[i]);
    free(head);
    for( int i = 0; i < path_count; i++ )
        free(paths[i]);
    free(paths);
    return 1;
}

/* The revision's files a world's list names, for `type_id`, sorted (NULL
 * entries none): what organize replaces in it. */
static int
list_revision_files(
    struct CP_Ctx* ctx,
    const char* path,
    char*** out)
{
    FILE* in = fopen(path, "rb");
    char line[2048];
    char cfg[256], srv[256];
    int count = 0;

    *out = NULL;
    if( !in )
        return -1;
    snprintf(cfg, sizeof(cfg), "configs/%s/", ctx->rev_name);
    snprintf(srv, sizeof(srv), "server/scripts/%s/", ctx->rev_name);
    while( fgets(line, sizeof(line), in) )
    {
        const char* s;

        line[strcspn(line, "\r\n")] = '\0';
        s = skip_blank(line);
        if( !*s || line_is_comment(s) )
            continue;
        if( strncmp(s, cfg, strlen(cfg)) == 0 || strncmp(s, srv, strlen(srv)) == 0 )
            push_str(out, &count, s);
    }
    fclose(in);
    qsort(*out, (size_t)count, sizeof(char*), cmp_str);
    return count;
}

/*
 * The lists of this world and of every other world that names the same files
 * of the revision (torirs names osrs243's): each gets the revision's new files
 * in place of the ones organize read, so organizing the revision once keeps
 * every world over it building, and organizing a world after its revision is
 * a run with nothing left to move. A world naming another set of the
 * revision's files cannot follow (it overrides one by naming its own copy:
 * step 5's "organize then name own file"): an error naming it.
 */
static int
rewrite_lists(
    struct CP_Ctx* ctx,
    const struct CP_OrganizeOptions* opts,
    enum CP_TypeId type_id,
    struct Written* written)
{
    const char* self = world_name(ctx->world_dir);
    char dir[1300];
    DIR* handle;
    struct dirent* entry;
    char** mine = NULL;
    int mine_count;
    int ok = 1;

    if( !rewrite_list(ctx, opts, type_id, written, self) )
        return 0;
    mine = malloc(((size_t)written->listed_count[type_id] + 1) * sizeof(char*));
    assert(mine);
    for( int i = 0; i < written->listed_count[type_id]; i++ )
        mine[i] = written->listed[type_id][i];
    mine_count = written->listed_count[type_id];
    qsort(mine, (size_t)mine_count, sizeof(char*), cmp_str);
    snprintf(dir, sizeof(dir), "%s/pack", ctx->srcdir);
    handle = opendir(dir);
    assert(handle);
    while( (entry = readdir(handle)) != NULL )
    {
        char path[1700];
        char** theirs;
        int n;
        int same;

        if( entry->d_name[0] == '.' || strcmp(entry->d_name, self) == 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s/%s.packsources", dir, entry->d_name, cp_type(type_id)->name);
        n = list_revision_files(ctx, path, &theirs);
        if( n <= 0 )
        {
            free(theirs);
            continue;
        }
        same = n == mine_count;
        for( int i = 0; same && i < n; i++ )
            same = strcmp(theirs[i], mine[i]) == 0;
        if( same )
        {
            ok = rewrite_list(ctx, opts, type_id, written, entry->d_name) && ok;
            printf("  %-11s pack/%s/%s.packsources follows (it names the same files of %s)\n",
                   cp_type(type_id)->name, entry->d_name, cp_type(type_id)->name, ctx->rev_name);
        }
        else
        {
            org_error("pack/%s/%s.packsources names another set of %s's %s files than pack/%s's (%d, not "
                      "%d): it cannot follow this organize",
                      entry->d_name, cp_type(type_id)->name, ctx->rev_name, cp_type(type_id)->name, self, n,
                      mine_count);
            ok = 0;
        }
        for( int i = 0; i < n; i++ )
            free(theirs[i]);
        free(theirs);
    }
    closedir(handle);
    free(mine);
    return ok;
}

/* ---- the run --------------------------------------------------------------------------- */

static int
move_into(
    const char* from,
    const char* to)
{
    if( !ensure_dirs(to) )
        return 0;
    remove(to); /* rename does not replace an existing file on Windows */
    return rename(from, to) == 0;
}

int
cp_organize_run(
    struct CP_Ctx* ctx,
    const struct CP_OrganizeOptions* opts)
{
    struct Resolved resolved;
    struct Written written;
    struct CP_OrganizeOptions run = *opts;
    char path[1600];
    char stage[1400];
    int ok = 1;
    FILE* deleted;

    assert(ctx);
    assert(opts);
    assert(opts->resolved);
    assert(opts->missed != CP_ORGANIZE_MISSED_UNSET);
    assert(opts->report);
    if( !resolved_load(&resolved, opts->resolved) )
        return 0;
    assert(opts->missed != CP_ORGANIZE_MISSED_EFFECTIVE || opts->effective);
    if( opts->missed == CP_ORGANIZE_MISSED_EFFECTIVE && !effective_load(&g_effective, opts->effective) )
    {
        resolved_free(&resolved);
        return 0;
    }
    memset(&written, 0, sizeof(written));
    memset(&g_report, 0, sizeof(g_report));
    /* A real run is staged whole first: nothing in the tree moves unless every
     * type organized. */
    if( !opts->dry_run )
    {
        snprintf(stage, sizeof(stage), "%s/stage", opts->report);
        run.dry_run = stage;
    }
    snprintf(path, sizeof(path), "%s/organize.lines.tsv", opts->report);
    if( !ensure_dirs(path) )
    {
        fprintf(stderr, "cachepack: organize: cannot make %s\n", opts->report);
        resolved_free(&resolved);
        resolved_free(&g_effective);
        return 0;
    }
    g_report.lines = fopen(path, "wb");
    snprintf(path, sizeof(path), "%s/organize.missed.tsv", opts->report);
    g_report.missed = fopen(path, "wb");
    snprintf(path, sizeof(path), "%s/organize.errors", opts->report);
    g_report.errors = fopen(path, "wb");
    assert(g_report.lines);
    assert(g_report.missed);
    assert(g_report.errors);
    fprintf(g_report.lines, "file:line\twhy\twhat\n");
    fprintf(g_report.missed, "type\tname\thome\tpolicy\tfields the table states and the record does not\n");
    printf("cachepack organize %s (revision %s, --missed=%s)%s\n", ctx->world_dir, ctx->rev_name,
           k_policy_names[opts->missed],
           opts->dry_run ? ", dry run" : "");
    /* Every type, even after one failed: the reports then say everything. */
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
        ok = organize_type(ctx, &run, &resolved, (enum CP_TypeId)t, &written) && ok;
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
        ok = rewrite_lists(ctx, &run, (enum CP_TypeId)t, &written) && ok;
    if( g_report.errors_count )
        ok = 0;
    snprintf(path, sizeof(path), "%s/organize.deleted", opts->report);
    deleted = fopen(path, "wb");
    assert(deleted);
    for( int i = 0; i < written.deleted_count; i++ )
        fprintf(deleted, "%s\n", written.deleted[i]);
    fclose(deleted);
    if( ok && !opts->dry_run )
    {
        /* Into the tree: the staged files, then the deletions. */
        for( int i = 0; i < written.count && ok; i++ )
        {
            char from[1800], to[1800];

            snprintf(from, sizeof(from), "%s/tree/%s", stage, written.rel[i]);
            snprintf(to, sizeof(to), "%s/%s", ctx->srcdir, written.rel[i]);
            if( !move_into(from, to) )
            {
                fprintf(stderr, "cachepack: organize: cannot move %s to %s: %s\n", from, to, strerror(errno));
                ok = 0;
            }
        }
        for( int i = 0; i < written.deleted_count && ok; i++ )
        {
            char at[1800];

            snprintf(at, sizeof(at), "%s/%s", ctx->srcdir, written.deleted[i]);
            if( remove(at) != 0 && errno != ENOENT )
            {
                fprintf(stderr, "cachepack: organize: cannot delete %s: %s\n", at, strerror(errno));
                ok = 0;
            }
        }
    }
    printf("organize: %ld file(s) written (%ld new), %ld deleted, %ld error(s); reports in %s\n",
           g_report.written_files, g_report.new_files, g_report.deleted_files, g_report.errors_count,
           opts->report);
    fclose(g_report.lines);
    fclose(g_report.missed);
    fclose(g_report.errors);
    for( int i = 0; i < written.count; i++ )
        free(written.rel[i]);
    free(written.rel);
    for( int i = 0; i < written.deleted_count; i++ )
        free(written.deleted[i]);
    free(written.deleted);
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        for( int i = 0; i < written.per_type_count[t]; i++ )
            free(written.per_type[t][i]);
        free(written.per_type[t]);
        for( int i = 0; i < written.listed_count[t]; i++ )
            free(written.listed[t][i]);
        free(written.listed[t]);
    }
    resolved_free(&resolved);
    resolved_free(&g_effective);
    return ok;
}

/* ---- client.crcs ------------------------------------------------------------------------- */

#define CRCS_GROUPS 256

static struct
{
    int loaded;
    int present;
    char path[1400];
    int has[CRCS_GROUPS];
    uint32_t crc[CRCS_GROUPS];
    int* ranges[CRCS_GROUPS]; /* pairs: first, last */
    int range_count[CRCS_GROUPS];
} g_crcs;

static void
crcs_path(
    struct CP_Ctx* ctx,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "%s/pack/%s/client.crcs", ctx->srcdir, ctx->rev_name);
}

int
cp_client_crcs_write(struct CP_Ctx* ctx)
{
    uint32_t crcs[CRCS_GROUPS];
    uint8_t present[CRCS_GROUPS];
    int count;
    char path[1400], tmp[1500];
    FILE* out;

    assert(ctx);
    count = cp_exact_stored_crcs(ctx->cache_dir, 2, crcs, present, CRCS_GROUPS);
    if( count < 0 )
    {
        fprintf(stderr, "cachepack: client.crcs: %s does not open\n", ctx->cache_dir);
        return 0;
    }
    crcs_path(ctx, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if( !ensure_dirs(tmp) )
    {
        fprintf(stderr, "cachepack: cannot make the folder of %s\n", path);
        return 0;
    }
    out = fopen(tmp, "wb");
    if( !out )
    {
        fprintf(stderr, "cachepack: cannot write %s: %s\n", tmp, strerror(errno));
        return 0;
    }
    fprintf(out, "// The %s cache's client config index as it stored it (cachepack unpack): per\n"
                 "// group, the crc32 of its stored container and the record ids it holds. The\n"
                 "// revision's own build checks its config groups against it; an organized type's\n"
                 "// client takes the revision's records from the ids. Written, never edited.\n",
            ctx->rev_name);
    for( int g = 0; g < count; g++ )
    {
        if( !present[g] )
            continue;
        fprintf(out, "group=%d crc=%08x", g, crcs[g]);
        for( int t = 0; t < CP_TYPE_COUNT; t++ )
        {
            struct CP_Group group;

            if( cp_type(t)->config_kind != g || (cp_type(t)->flags & CP_TYPE_NO_ENCODER) ||
                !cp_group_open(ctx, (enum CP_TypeId)t, &group) )
                continue;
            fprintf(out, " ids=");
            for( int i = 0; i < group.count; )
            {
                int first = group.ids ? group.ids[i] : i;
                int last = first;

                while( i + 1 < group.count && (group.ids ? group.ids[i + 1] : i + 1) == last + 1 )
                {
                    i++;
                    last++;
                }
                i++;
                if( first == last )
                    fprintf(out, "%s%d", first == (group.ids ? group.ids[0] : 0) ? "" : ",", first);
                else
                    fprintf(out, "%s%d-%d", first == (group.ids ? group.ids[0] : 0) ? "" : ",", first, last);
            }
            cp_group_free(&group);
            break;
        }
        fputc('\n', out);
    }
    if( fclose(out) != 0 )
        return 0;
    remove(path);
    if( rename(tmp, path) != 0 )
        return 0;
    printf("  wrote %s\n", path);
    return 1;
}

static int
crcs_load(struct CP_Ctx* ctx)
{
    char path[1400];
    FILE* in;
    char line[1 << 16];

    crcs_path(ctx, path, sizeof(path));
    if( g_crcs.loaded && strcmp(g_crcs.path, path) == 0 )
        return g_crcs.present;
    cp_client_crcs_drop();
    g_crcs.loaded = 1;
    snprintf(g_crcs.path, sizeof(g_crcs.path), "%s", path);
    in = fopen(path, "rb");
    if( !in )
        return 0;
    g_crcs.present = 1;
    while( fgets(line, sizeof(line), in) )
    {
        int g;
        unsigned crc;
        char* ids;

        if( line[0] == '/' || sscanf(line, "group=%d crc=%x", &g, &crc) != 2 || g < 0 || g >= CRCS_GROUPS )
            continue;
        g_crcs.has[g] = 1;
        g_crcs.crc[g] = crc;
        ids = strstr(line, " ids=");
        if( !ids )
            continue;
        for( char* p = ids + 5; *p && *p != '\n' && *p != '\r'; )
        {
            long a = strtol(p, &p, 10);
            long b = a;

            if( *p == '-' )
                b = strtol(p + 1, &p, 10);
            g_crcs.ranges[g] = realloc(g_crcs.ranges[g], (size_t)(g_crcs.range_count[g] + 1) * 2 * sizeof(int));
            assert(g_crcs.ranges[g]);
            g_crcs.ranges[g][g_crcs.range_count[g] * 2] = (int)a;
            g_crcs.ranges[g][g_crcs.range_count[g] * 2 + 1] = (int)b;
            g_crcs.range_count[g]++;
            if( *p == ',' )
                p++;
        }
    }
    fclose(in);
    return 1;
}

int
cp_client_crcs_has(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id)
{
    int g = cp_type(type_id)->config_kind;
    int lo = 0, hi;

    assert(ctx);
    if( !crcs_load(ctx) || g < 0 || g >= CRCS_GROUPS || !g_crcs.has[g] || !g_crcs.ranges[g] )
        return -1;
    hi = g_crcs.range_count[g] - 1;
    while( lo <= hi )
    {
        int mid = (lo + hi) / 2;

        if( id < g_crcs.ranges[g][mid * 2] )
            hi = mid - 1;
        else if( id > g_crcs.ranges[g][mid * 2 + 1] )
            lo = mid + 1;
        else
            return 1;
    }
    return 0;
}

/* The labelled revision's own cache (cp_client_crcs_official): where a refused
 * group's records are read back to say which record and which key differ. */
static char g_crcs_official[4096];
/* The last refusal's one sentence (cp_client_crcs_refusal). */
static char g_crcs_refusal[1400];

const char*
cp_client_crcs_refusal(void)
{
    return g_crcs_refusal;
}

void
cp_client_crcs_refusal_clear(void)
{
    g_crcs_refusal[0] = '\0';
}

void
cp_client_crcs_official(const char* cache_dir)
{
    snprintf(g_crcs_official, sizeof(g_crcs_official), "%s", cache_dir ? cache_dir : "");
}

/* One config group's files: its archive (ids) and their bytes. */
struct crcs_group
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* files;
};

static int
crcs_group_load(
    struct Tool_Dat2Cache* cache,
    int group,
    struct crcs_group* out)
{
    memset(out, 0, sizeof(*out));
    out->archive = RSCache_Dat2DiskArchiveNewLoad(cache->disk, 2, group);
    if( !out->archive )
        return 0;
    if( !RSCache_Dat2DiskArchiveInitMetadata(cache->disk, out->archive) || out->archive->file_count <= 0 )
        return 0;
    out->files = RSCache_FileListNewFromDecode(out->archive->data, out->archive->data_size,
                                               out->archive->file_count);
    return out->files != NULL;
}

static void
crcs_group_free(struct crcs_group* g)
{
    if( g->files )
        RSCache_FileListFree(g->files);
    if( g->archive )
        RSCache_Dat2DiskArchiveFree(g->archive);
    memset(g, 0, sizeof(*g));
}

/* A decoded line's key: `key`, or `param:<name>` for a param map entry. */
static void
crcs_line_key(
    const char* line,
    char* out,
    size_t out_size)
{
    const char* eq = strchr(line, '=');
    size_t n = eq ? (size_t)(eq - line) : strlen(line);

    if( eq && n == 5 && strncmp(line, "param", 5) == 0 )
    {
        const char* comma = strchr(eq + 1, ',');
        size_t m = comma ? (size_t)(comma - eq - 1) : strlen(eq + 1);
        snprintf(out, out_size, "param:%.*s", (int)m, eq + 1);
        return;
    }
    snprintf(out, out_size, "%.*s", (int)n, line);
}

/* Every value `lines` states for `key`, joined with "; " ("" when none). */
static void
crcs_key_value(
    const struct CP_Lines* lines,
    const char* key,
    char* out,
    size_t out_size)
{
    size_t at = 0;

    out[0] = '\0';
    for( int i = 0; i < lines->count; i++ )
    {
        char k[128];
        const char* eq;

        crcs_line_key(lines->lines[i], k, sizeof(k));
        eq = strchr(lines->lines[i], '=');
        if( strcmp(k, key) != 0 || !eq )
            continue;
        at += (size_t)snprintf(out + at, at < out_size ? out_size - at : 0, "%s%s", at ? "; " : "", eq + 1);
        if( at >= out_size )
            break;
    }
}

/*
 * The records of client config group `group` whose bytes in the packed client
 * at `out_dir` are not the revision's own cache's (g_crcs_official): each
 * decoded both ways and the keys that differ named, at most a few. The first
 * difference goes in `first` for the refusal's one sentence. Returns how many
 * records differ, -1 when the caches do not open.
 */
static int
crcs_name_records(
    struct CP_Ctx* ctx,
    const char* out_dir,
    int group,
    char* first,
    size_t first_size)
{
    enum
    {
        SHOWN_MAX = 5,
        KEYS_MAX = 4
    };
    struct Tool_Dat2Cache theirs;
    struct Tool_Dat2Cache ours;
    struct crcs_group a;
    struct crcs_group b;
    int type_id = -1;
    int differ = 0;
    int i = 0;
    int j = 0;

    first[0] = '\0';
    for( int t = 0; t < CP_TYPE_COUNT && type_id < 0; t++ )
        if( cp_type(t)->config_kind == group )
            type_id = t;
    if( !g_crcs_official[0] || type_id < 0 )
        return -1;
    memset(&theirs, 0, sizeof(theirs));
    memset(&ours, 0, sizeof(ours));
    if( !tool_dat2_open(g_crcs_official, &ctx->profile, &theirs) )
        return -1;
    if( !tool_dat2_open(out_dir, &ctx->profile, &ours) )
    {
        tool_dat2_close(&theirs);
        return -1;
    }
    if( !crcs_group_load(&theirs, group, &a) || !crcs_group_load(&ours, group, &b) )
    {
        crcs_group_free(&a);
        crcs_group_free(&b);
        tool_dat2_close(&theirs);
        tool_dat2_close(&ours);
        return -1;
    }
    /* Both id lists ascend: walk them together. */
    while( i < a.archive->file_count || j < b.archive->file_count )
    {
        int const ia = i < a.archive->file_count ? a.archive->file_ids[i] : 0x7fffffff;
        int const ib = j < b.archive->file_count ? b.archive->file_ids[j] : 0x7fffffff;
        int const id = ia < ib ? ia : ib;
        int const sa = ia == id ? i++ : -1;
        int const sb = ib == id ? j++ : -1;
        const char* name;
        char label[160];
        struct CP_Lines la;
        struct CP_Lines lb;
        int keys = 0;

        if( sa >= 0 && sb >= 0 && a.files->file_sizes[sa] == b.files->file_sizes[sb]
            && memcmp(a.files->files[sa], b.files->files[sb], (size_t)a.files->file_sizes[sa]) == 0 )
            continue;
        differ++;
        if( differ > SHOWN_MAX )
            continue;
        name = cp_name_get(ctx, (enum CP_TypeId)type_id, id);
        if( name )
            snprintf(label, sizeof(label), "%s %s (id %d)", cp_type(type_id)->name, name, id);
        else
            snprintf(label, sizeof(label), "%s %d", cp_type(type_id)->name, id);
        if( sa < 0 || sb < 0 )
        {
            fprintf(stderr, "cachepack:   %s: %s\n", label,
                    sa < 0 ? "the tree states a record Jagex's cache does not hold"
                           : "Jagex's cache holds a record the tree does not state");
            if( !first[0] )
                snprintf(first, first_size, "%s %s", label,
                         sa < 0 ? "is a record Jagex's cache does not hold" : "is missing from the tree");
            continue;
        }
        cp_lines_init(&la);
        cp_lines_init(&lb);
        if( cp_type(type_id)->unpack(ctx, id, (const uint8_t*)a.files->files[sa], a.files->file_sizes[sa], &la)
            && cp_type(type_id)->unpack(ctx, id, (const uint8_t*)b.files->files[sb], b.files->file_sizes[sb], &lb) )
        {
            /* Each key either side states, once, in the order they come. */
            for( int side = 0; side < 2 && keys < KEYS_MAX; side++ )
            {
                const struct CP_Lines* lines = side ? &lb : &la;
                for( int k = 0; k < lines->count && keys < KEYS_MAX; k++ )
                {
                    char key[128];
                    char va[512];
                    char vb[512];
                    int seen = 0;

                    crcs_line_key(lines->lines[k], key, sizeof(key));
                    for( int e = 0; e < k && !seen; e++ )
                    {
                        char earlier[128];
                        crcs_line_key(lines->lines[e], earlier, sizeof(earlier));
                        seen = strcmp(earlier, key) == 0;
                    }
                    if( !seen && side == 1 )
                    {
                        for( int e = 0; e < la.count && !seen; e++ )
                        {
                            char earlier[128];
                            crcs_line_key(la.lines[e], earlier, sizeof(earlier));
                            seen = strcmp(earlier, key) == 0;
                        }
                    }
                    if( seen )
                        continue;
                    crcs_key_value(&la, key, va, sizeof(va));
                    crcs_key_value(&lb, key, vb, sizeof(vb));
                    if( strcmp(va, vb) == 0 )
                        continue;
                    keys++;
                    fprintf(stderr, "cachepack:   %s: `%s` -- Jagex's cache: `%s`, the tree: `%s`\n", label, key,
                            va[0] ? va : "(not stated)", vb[0] ? vb : "(not stated)");
                    if( !first[0] )
                        snprintf(first, first_size, "%s states `%s` = `%s` where Jagex's cache says `%s`", label,
                                 key, vb[0] ? vb : "(not stated)", va[0] ? va : "(not stated)");
                }
            }
        }
        if( keys == 0 )
        {
            fprintf(stderr, "cachepack:   %s: its bytes differ (no key of its decoded text does)\n", label);
            if( !first[0] )
                snprintf(first, first_size, "%s is encoded otherwise than Jagex's cache", label);
        }
        cp_lines_free(&la);
        cp_lines_free(&lb);
    }
    if( differ > SHOWN_MAX )
        fprintf(stderr, "cachepack:   ... and %d more record(s)\n", differ - SHOWN_MAX);
    crcs_group_free(&a);
    crcs_group_free(&b);
    tool_dat2_close(&theirs);
    tool_dat2_close(&ours);
    return differ;
}

int
cp_client_crcs_check(
    struct CP_Ctx* ctx,
    const char* out_dir)
{
    const char* world;
    uint32_t crcs[CRCS_GROUPS];
    uint8_t present[CRCS_GROUPS];
    int count;
    int ok = 1;

    assert(ctx);
    assert(out_dir);
    world = world_name(ctx->world_dir);
    if( strcmp(world, ctx->rev_name) != 0 || !crcs_load(ctx) )
        return 1;
    count = cp_exact_stored_crcs(out_dir, 2, crcs, present, CRCS_GROUPS);
    if( count < 0 )
        return 1; /* a generation with no cache of its own: nothing packed here to check */
    for( int g = 0; g < CRCS_GROUPS; g++ )
    {
        int packed = g < count && present[g];
        const char* type = NULL;

        if( !packed && !g_crcs.has[g] )
            continue;
        /* A partial generation (a development store's following build) holds
         * only the groups it wrote; the rest are the previous generation's,
         * checked when it was built. */
        if( !packed && ctx->gen_partial )
            continue;
        if( packed && g_crcs.has[g] && crcs[g] == g_crcs.crc[g] )
            continue;
        for( int t = 0; t < CP_TYPE_COUNT && !type; t++ )
        {
            if( cp_type(t)->config_kind == g )
                type = cp_type(t)->name;
        }
        {
            /* Which records, which keys (the revision's own cache read back);
             * then ONE sentence, last, the line an editor shows its author. */
            char first[1024];
            int const differ = packed ? crcs_name_records(ctx, out_dir, g, first, sizeof(first)) : -1;

            if( differ > 0 )
                snprintf(g_crcs_refusal, sizeof(g_crcs_refusal),
                         "refused: %s is a labelled revision and its client is Jagex's cache: %s "
                         "(%d record(s) of client config group %d (%s) differ); make this change in a world",
                         ctx->rev_name, first, differ, g, type ? type : "undecoded");
            else
                snprintf(g_crcs_refusal, sizeof(g_crcs_refusal),
                         "refused: %s is a labelled revision and its client is Jagex's cache: its "
                         "client config group %d (%s) is not the cache's (crc %08x, %s's %08x), a record of it "
                         "says something the cache does not; make this change in a world",
                         ctx->rev_name, g, type ? type : "undecoded", packed ? crcs[g] : 0, g_crcs.path,
                         g_crcs.has[g] ? g_crcs.crc[g] : 0);
            fprintf(stderr, "cachepack: %s\n", g_crcs_refusal);
        }
        ok = 0;
    }
    return ok;
}

void
cp_client_crcs_drop(void)
{
    for( int g = 0; g < CRCS_GROUPS; g++ )
        free(g_crcs.ranges[g]);
    memset(&g_crcs, 0, sizeof(g_crcs));
}
