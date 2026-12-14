/*
 * Per-record reuse inside a config type: cp_records.h is the design note.
 */
#include "cp_records.h"

#include "cachepack.h"
#include "cp_incremental.h"
#include "cp_merge.h"
#include "cp_prevbuild.h"
#include "cp_text.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REC_MAGIC "TRPRECS2"

struct rec_block
{
    char* name;
    uint64_t offset;
    uint32_t length;
    uint64_t hash;
};

struct rec_file
{
    char* path;
    struct CP_Read read; /* .path unused (NULL): `path` names it */
    int block_count;
    struct rec_block* blocks;
    /* The export only: the keys it states, and states more than once. */
    int learned;
    int seen0_count;
    char** seen0;
    int multi_count;
    char** multi;
    /* This build: the whole file's bytes when it was read to be indexed, and
     * the plan's blocks' text. */
    char* bytes;
    size_t size;
    char* dtext;
    size_t dsize;
};

struct rec_pair
{
    char* a;
    char* b;
};

struct rec_type
{
    int present;
    int file_count;
    struct rec_file* files;
    /* Every record name and its id then (cp_name_find; -1: none). */
    int name_count;
    char** names;
    int32_t* ids;
    /* (record, client-key entry its lines used) and (record, own record name
     * its encoding asked for). */
    int hit_count;
    int hit_capacity;
    struct rec_pair* hits;
    int ref_count;
    int ref_capacity;
    struct rec_pair* refs;
    /* The records that leave a server field to a default ((name, "")). */
    int def_count;
    int def_capacity;
    struct rec_pair* defs;
    /* The merge learnt a list key above the export while packing it. */
    int rank_multi;
};

/* A set of strings (borrowed), open addressing. */
struct rec_set
{
    const char** slots;
    uint32_t mask;
    int count;
};

struct rec_plan
{
    int made;
    int ok; /* the type may be packed record by record */
    struct rec_set planned;
    /* The previous build's ids of the planned records. */
    int32_t* old_ids;
    int old_id_count;
    /* This build: halves packed, and how. */
    int want;
    int delta_now;
    int client_packed;
    int client_delta;
    int server_packed;
    int server_delta;
    int was_delta;
    int multi_at_begin;
    int names_done;
};

static void type_finish(int type);

static int g_started;
static struct rec_type g_prev[CP_TYPE_COUNT];
static struct rec_type g_cur[CP_TYPE_COUNT];
static struct rec_plan g_plan[CP_TYPE_COUNT];
static int g_rank_multi;
static int g_hit_type = -1;
static int g_cur_type = -1;
static const char* g_cur_name;

/* ---- small helpers -------------------------------------------------------- */

static uint64_t
fnv64(
    uint64_t h,
    const void* data,
    size_t size)
{
    const uint8_t* p = data;

    for( size_t i = 0; i < size; i++ )
    {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static uint32_t
str_hash(const char* s)
{
    return (uint32_t)fnv64(1469598103934665603ull, s, strlen(s));
}

static void
set_add(
    struct rec_set* set,
    const char* s)
{
    uint32_t slot;

    if( (uint32_t)(set->count + 1) * 2 > (set->slots ? set->mask + 1 : 0) )
    {
        uint32_t capacity = set->slots ? (set->mask + 1) * 2 : 64;
        const char** old = set->slots;
        uint32_t old_capacity = set->slots ? set->mask + 1 : 0;

        set->slots = calloc(capacity, sizeof(*set->slots));
        assert(set->slots);
        set->mask = capacity - 1;
        for( uint32_t i = 0; i < old_capacity; i++ )
        {
            if( !old[i] )
                continue;
            slot = str_hash(old[i]) & set->mask;
            while( set->slots[slot] )
                slot = (slot + 1) & set->mask;
            set->slots[slot] = old[i];
        }
        free(old);
    }
    slot = str_hash(s) & set->mask;
    while( set->slots[slot] )
    {
        if( strcmp(set->slots[slot], s) == 0 )
            return;
        slot = (slot + 1) & set->mask;
    }
    set->slots[slot] = s;
    set->count++;
}

static int
set_has(
    const struct rec_set* set,
    const char* s)
{
    uint32_t slot;

    if( !set->slots )
        return 0;
    slot = str_hash(s) & set->mask;
    while( set->slots[slot] )
    {
        if( strcmp(set->slots[slot], s) == 0 )
            return 1;
        slot = (slot + 1) & set->mask;
    }
    return 0;
}

static void
set_free(struct rec_set* set)
{
    free(set->slots);
    memset(set, 0, sizeof(*set));
}

static char*
dup_str(const char* s)
{
    char* d = strdup(s);

    assert(d);
    return d;
}

static void
pair_push(
    struct rec_pair** items,
    int* count,
    int* capacity,
    const char* a,
    const char* b)
{
    if( *count == *capacity )
    {
        *capacity = *capacity ? *capacity * 2 : 64;
        *items = realloc(*items, (size_t)*capacity * sizeof(**items));
        assert(*items);
    }
    (*items)[*count].a = dup_str(a);
    (*items)[*count].b = dup_str(b);
    (*count)++;
}

static void
file_free(struct rec_file* f)
{
    free(f->path);
    for( int b = 0; b < f->block_count; b++ )
        free(f->blocks[b].name);
    free(f->blocks);
    for( int i = 0; i < f->seen0_count; i++ )
        free(f->seen0[i]);
    free(f->seen0);
    for( int i = 0; i < f->multi_count; i++ )
        free(f->multi[i]);
    free(f->multi);
    free(f->bytes);
    free(f->dtext);
    memset(f, 0, sizeof(*f));
}

static void
type_free(struct rec_type* t)
{
    for( int i = 0; i < t->file_count; i++ )
        file_free(&t->files[i]);
    free(t->files);
    for( int i = 0; i < t->name_count; i++ )
        free(t->names[i]);
    free(t->names);
    free(t->ids);
    for( int i = 0; i < t->hit_count; i++ )
    {
        free(t->hits[i].a);
        free(t->hits[i].b);
    }
    free(t->hits);
    for( int i = 0; i < t->ref_count; i++ )
    {
        free(t->refs[i].a);
        free(t->refs[i].b);
    }
    free(t->refs);
    for( int i = 0; i < t->def_count; i++ )
    {
        free(t->defs[i].a);
        free(t->defs[i].b);
    }
    free(t->defs);
    memset(t, 0, sizeof(*t));
}

static void
file_copy_index(
    struct rec_file* to,
    const struct rec_file* from)
{
    to->read = from->read;
    to->block_count = from->block_count;
    to->blocks = calloc((size_t)from->block_count + 1, sizeof(*to->blocks));
    assert(to->blocks);
    for( int b = 0; b < from->block_count; b++ )
    {
        to->blocks[b] = from->blocks[b];
        to->blocks[b].name = dup_str(from->blocks[b].name);
    }
    to->learned = from->learned;
    to->seen0_count = from->seen0_count;
    to->seen0 = calloc((size_t)from->seen0_count + 1, sizeof(char*));
    assert(to->seen0);
    for( int i = 0; i < from->seen0_count; i++ )
        to->seen0[i] = dup_str(from->seen0[i]);
    to->multi_count = from->multi_count;
    to->multi = calloc((size_t)from->multi_count + 1, sizeof(char*));
    assert(to->multi);
    for( int i = 0; i < from->multi_count; i++ )
        to->multi[i] = dup_str(from->multi[i]);
}

/* The whole file, untracked (the caller notes the read). NULL when it does
 * not open. */
static char*
read_whole(
    const char* path,
    size_t* out_size)
{
    FILE* f;
    char* bytes = NULL;
    long size;

    *out_size = 0;
    cp_track_suspend();
    f = fopen(path, "rb");
    if( f && fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) >= 0 && fseek(f, 0, SEEK_SET) == 0 )
    {
        bytes = malloc((size_t)size + 1);
        assert(bytes);
        if( fread(bytes, 1, (size_t)size, f) != (size_t)size )
        {
            free(bytes);
            bytes = NULL;
        }
        else
        {
            bytes[size] = '\0';
            *out_size = (size_t)size;
        }
    }
    if( f )
        fclose(f);
    cp_track_resume();
    return bytes;
}

/*
 * A file's blocks as config_file_read (cp_text.c) cuts them: a line whose
 * text, its line ending stripped, starts with '[' opens one, named by what
 * stands between the brackets; it runs to the next such line. The bytes
 * before the first are comments and blank lines (anything else does not
 * parse). Each block's hash is of its bytes, comments and all.
 */
static void
file_scan(
    struct rec_file* f,
    const char* bytes,
    size_t size)
{
    size_t at = 0;
    int capacity = 0;
    int open = -1;

    f->block_count = 0;
    while( at < size )
    {
        const char* line = bytes + at;
        const char* newline = memchr(line, '\n', size - at);
        size_t length = newline ? (size_t)(newline - line) + 1 : size - at;
        size_t text = length;

        while( text > 0 && (line[text - 1] == '\n' || line[text - 1] == '\r') )
            text--;
        if( text > 0 && line[0] == '[' )
        {
            if( open >= 0 )
                f->blocks[open].length = (uint32_t)(at - f->blocks[open].offset);
            if( f->block_count == capacity )
            {
                capacity = capacity ? capacity * 2 : 256;
                f->blocks = realloc(f->blocks, (size_t)capacity * sizeof(*f->blocks));
                assert(f->blocks);
            }
            open = f->block_count++;
            f->blocks[open].offset = at;
            f->blocks[open].name = malloc(text);
            assert(f->blocks[open].name);
            /* "[name]": the name; an unclosed header does not parse anyway. */
            if( text >= 2 && line[text - 1] == ']' )
            {
                memcpy(f->blocks[open].name, line + 1, text - 2);
                f->blocks[open].name[text - 2] = '\0';
            }
            else
            {
                memcpy(f->blocks[open].name, line + 1, text - 1);
                f->blocks[open].name[text - 1] = '\0';
            }
        }
        at += length;
    }
    if( open >= 0 )
        f->blocks[open].length = (uint32_t)(size - f->blocks[open].offset);
    for( int b = 0; b < f->block_count; b++ )
        f->blocks[b].hash = fnv64(1469598103934665603ull, bytes + f->blocks[b].offset,
                                  f->blocks[b].length);
}

/* What the merge learns from the export, kept with its index. */
static void
file_learn(
    struct rec_file* f,
    const struct CP_ConfigFile* layer)
{
    struct CP_MergeSet scratch;

    memset(&scratch, 0, sizeof(scratch));
    for( int b = 0; b < layer->count; b++ )
        cp_merge_learn(&scratch, &layer->configs[b]);
    f->seen0_count = scratch.seen0_count;
    f->seen0 = calloc((size_t)scratch.seen0_count + 1, sizeof(char*));
    assert(f->seen0);
    for( int i = 0; i < scratch.seen0_count; i++ )
        f->seen0[i] = dup_str(scratch.seen0[i]);
    f->multi_count = scratch.multi_count;
    f->multi = calloc((size_t)scratch.multi_count + 1, sizeof(char*));
    assert(f->multi);
    for( int i = 0; i < scratch.multi_count; i++ )
        f->multi[i] = dup_str(scratch.multi[i]);
    f->learned = 1;
    cp_merge_free(&scratch);
}

static int
name_id_quiet(
    struct CP_Ctx* ctx,
    int type,
    const char* name)
{
    int saved = g_cp_recording;
    int id;

    g_cp_recording = 0;
    id = cp_name_find(ctx, (enum CP_TypeId)type, name);
    g_cp_recording = saved;
    return id;
}

/* ---- the index on disk ---------------------------------------------------- */

static int
w_u32(
    FILE* f,
    uint32_t v)
{
    return fwrite(&v, sizeof(v), 1, f) == 1;
}

static int
w_u64(
    FILE* f,
    uint64_t v)
{
    return fwrite(&v, sizeof(v), 1, f) == 1;
}

static int
w_str(
    FILE* f,
    const char* s)
{
    uint32_t n = (uint32_t)strlen(s);

    return w_u32(f, n) && fwrite(s, 1, n, f) == n;
}

struct rd
{
    const uint8_t* p;
    const uint8_t* end;
    int bad;
};

static uint32_t
r_u32(struct rd* r)
{
    uint32_t v = 0;

    if( r->bad || (size_t)(r->end - r->p) < sizeof(v) )
    {
        r->bad = 1;
        return 0;
    }
    memcpy(&v, r->p, sizeof(v));
    r->p += sizeof(v);
    return v;
}

static uint64_t
r_u64(struct rd* r)
{
    uint64_t v = 0;

    if( r->bad || (size_t)(r->end - r->p) < sizeof(v) )
    {
        r->bad = 1;
        return 0;
    }
    memcpy(&v, r->p, sizeof(v));
    r->p += sizeof(v);
    return v;
}

static char*
r_str(struct rd* r)
{
    uint32_t n = r_u32(r);
    char* s;

    if( r->bad || (size_t)(r->end - r->p) < n )
    {
        r->bad = 1;
        return dup_str("");
    }
    s = malloc((size_t)n + 1);
    assert(s);
    memcpy(s, r->p, n);
    s[n] = '\0';
    r->p += n;
    return s;
}

static int
type_write(
    FILE* f,
    int type,
    const struct rec_type* t)
{
    int ok = w_u32(f, (uint32_t)type) && w_u32(f, (uint32_t)t->file_count);

    for( int i = 0; ok && i < t->file_count; i++ )
    {
        const struct rec_file* rf = &t->files[i];

        ok = w_str(f, rf->path) && w_u32(f, (uint32_t)rf->read.found) &&
             w_u64(f, (uint64_t)rf->read.size) && w_u64(f, rf->read.stamp) &&
             w_u32(f, (uint32_t)rf->read.racy) && w_u64(f, rf->read.content) &&
             w_u32(f, (uint32_t)rf->block_count);
        for( int b = 0; ok && b < rf->block_count; b++ )
            ok = w_str(f, rf->blocks[b].name) && w_u64(f, rf->blocks[b].offset) &&
                 w_u32(f, rf->blocks[b].length) && w_u64(f, rf->blocks[b].hash);
        ok = ok && w_u32(f, (uint32_t)rf->learned) && w_u32(f, (uint32_t)rf->seen0_count);
        for( int k = 0; ok && k < rf->seen0_count; k++ )
            ok = w_str(f, rf->seen0[k]);
        ok = ok && w_u32(f, (uint32_t)rf->multi_count);
        for( int k = 0; ok && k < rf->multi_count; k++ )
            ok = w_str(f, rf->multi[k]);
    }
    ok = ok && w_u32(f, (uint32_t)t->name_count);
    for( int i = 0; ok && i < t->name_count; i++ )
        ok = w_str(f, t->names[i]) && w_u32(f, (uint32_t)t->ids[i]);
    ok = ok && w_u32(f, (uint32_t)t->hit_count);
    for( int i = 0; ok && i < t->hit_count; i++ )
        ok = w_str(f, t->hits[i].a) && w_str(f, t->hits[i].b);
    ok = ok && w_u32(f, (uint32_t)t->ref_count);
    for( int i = 0; ok && i < t->ref_count; i++ )
        ok = w_str(f, t->refs[i].a) && w_str(f, t->refs[i].b);
    ok = ok && w_u32(f, (uint32_t)t->def_count);
    for( int i = 0; ok && i < t->def_count; i++ )
        ok = w_str(f, t->defs[i].a);
    return ok && w_u32(f, (uint32_t)t->rank_multi);
}

static int
type_read(
    struct rd* r,
    struct rec_type* t)
{
    t->file_count = (int)r_u32(r);
    if( r->bad || t->file_count < 0 || t->file_count > 100000 )
        return 0;
    t->files = calloc((size_t)t->file_count + 1, sizeof(*t->files));
    assert(t->files);
    for( int i = 0; !r->bad && i < t->file_count; i++ )
    {
        struct rec_file* rf = &t->files[i];

        rf->path = r_str(r);
        rf->read.kind = CP_READ_FILE;
        rf->read.found = (int)r_u32(r);
        rf->read.size = (int64_t)r_u64(r);
        rf->read.stamp = r_u64(r);
        rf->read.racy = (int)r_u32(r);
        rf->read.content = r_u64(r);
        rf->block_count = (int)r_u32(r);
        if( r->bad || rf->block_count < 0 || rf->block_count > 10000000 )
            return 0;
        rf->blocks = calloc((size_t)rf->block_count + 1, sizeof(*rf->blocks));
        assert(rf->blocks);
        for( int b = 0; !r->bad && b < rf->block_count; b++ )
        {
            rf->blocks[b].name = r_str(r);
            rf->blocks[b].offset = r_u64(r);
            rf->blocks[b].length = r_u32(r);
            rf->blocks[b].hash = r_u64(r);
        }
        rf->learned = (int)r_u32(r);
        rf->seen0_count = (int)r_u32(r);
        if( r->bad || rf->seen0_count < 0 || rf->seen0_count > 1000000 )
            return 0;
        rf->seen0 = calloc((size_t)rf->seen0_count + 1, sizeof(char*));
        assert(rf->seen0);
        for( int k = 0; k < rf->seen0_count; k++ )
            rf->seen0[k] = r_str(r);
        rf->multi_count = (int)r_u32(r);
        if( r->bad || rf->multi_count < 0 || rf->multi_count > 1000000 )
            return 0;
        rf->multi = calloc((size_t)rf->multi_count + 1, sizeof(char*));
        assert(rf->multi);
        for( int k = 0; k < rf->multi_count; k++ )
            rf->multi[k] = r_str(r);
    }
    t->name_count = (int)r_u32(r);
    if( r->bad || t->name_count < 0 || t->name_count > 10000000 )
        return 0;
    t->names = calloc((size_t)t->name_count + 1, sizeof(char*));
    t->ids = calloc((size_t)t->name_count + 1, sizeof(int32_t));
    assert(t->names);
    assert(t->ids);
    for( int i = 0; i < t->name_count; i++ )
    {
        t->names[i] = r_str(r);
        t->ids[i] = (int32_t)r_u32(r);
    }
    {
        int n = (int)r_u32(r);

        for( int i = 0; !r->bad && i < n; i++ )
        {
            char* a = r_str(r);
            char* b = r_str(r);

            pair_push(&t->hits, &t->hit_count, &t->hit_capacity, a, b);
            free(a);
            free(b);
        }
        n = (int)r_u32(r);
        for( int i = 0; !r->bad && i < n; i++ )
        {
            char* a = r_str(r);
            char* b = r_str(r);

            pair_push(&t->refs, &t->ref_count, &t->ref_capacity, a, b);
            free(a);
            free(b);
        }
        n = (int)r_u32(r);
        for( int i = 0; !r->bad && i < n; i++ )
        {
            char* a = r_str(r);

            pair_push(&t->defs, &t->def_count, &t->def_capacity, a, "");
            free(a);
        }
    }
    t->rank_multi = (int)r_u32(r);
    return !r->bad;
}

/* cp_records_end_keep's index, held for the next build of this process
 * (the build service): its g_prev, never read back from a file. */
static int g_held;

int
cp_records_held_names_hash(
    const char* path,
    uint64_t* out)
{
    char want[4096];

    assert(path);
    assert(out);
    if( !g_held || !cp_path_canonical(path, want, sizeof(want)) )
        return 0;
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        for( int i = 0; g_prev[t].present && i < g_prev[t].file_count; i++ )
        {
            const struct rec_file* f = &g_prev[t].files[i];
            char have[4096];
            uint64_t sum = 0;

            if( !f->path || !cp_path_canonical(f->path, have, sizeof(have)) || strcmp(have, want) != 0 )
                continue;
            /* torirspack_submit.c's order-free hash of a file's block names. */
            for( int b = 0; b < f->block_count; b++ )
            {
                uint64_t h = 1469598103934665603ull;

                for( const char* c = f->blocks[b].name; *c; c++ )
                    h = (h ^ (uint8_t)*c) * 1099511628211ull;
                sum += h * 0x9E3779B97F4A7C15ull;
            }
            *out = sum ^ ((uint64_t)f->block_count * 0xC2B2AE3D27D4EB4Full);
            return 1;
        }
    }
    return 0;
}

int
cp_records_write_held(const char* path)
{
    char fresh[1400];
    FILE* f;
    uint32_t count = 0;
    int ok;

    assert(path);
    if( !g_held || g_started )
        return 0;
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
        count += g_prev[t].present ? 1 : 0;
    snprintf(fresh, sizeof(fresh), "%s.new", path);
    cp_track_suspend();
    f = fopen(fresh, "wb");
    ok = f && fwrite(REC_MAGIC, 1, 8, f) == 8 && w_u32(f, count);
    for( int t = 0; ok && t < CP_TYPE_COUNT; t++ )
    {
        if( g_prev[t].present )
            ok = type_write(f, t, &g_prev[t]);
    }
    if( f && fclose(f) != 0 )
        ok = 0;
    remove(path);
    if( !ok || rename(fresh, path) != 0 )
    {
        remove(fresh);
        ok = 0;
    }
    cp_track_resume();
    return ok;
}

void
cp_records_start_held(void)
{
    if( !g_held )
    {
        cp_records_start(NULL);
        return;
    }
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        type_free(&g_cur[t]);
        set_free(&g_plan[t].planned);
        free(g_plan[t].old_ids);
        memset(&g_plan[t], 0, sizeof(g_plan[t]));
    }
    g_held = 0;
    g_started = 1;
    g_rank_multi = 0;
}

void
cp_records_start(const char* previous_path)
{
    size_t size = 0;
    char* bytes;
    struct rd r;
    uint32_t count;

    g_held = 0;
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        type_free(&g_prev[t]);
        type_free(&g_cur[t]);
        set_free(&g_plan[t].planned);
        free(g_plan[t].old_ids);
        memset(&g_plan[t], 0, sizeof(g_plan[t]));
    }
    g_started = 1;
    g_rank_multi = 0;
    if( !previous_path )
        return;
    bytes = read_whole(previous_path, &size);
    if( !bytes )
        return;
    r.p = (const uint8_t*)bytes;
    r.end = r.p + size;
    r.bad = size < 8 || memcmp(bytes, REC_MAGIC, 8) != 0;
    r.p += 8;
    count = r_u32(&r);
    for( uint32_t i = 0; !r.bad && i < count; i++ )
    {
        int type = (int)r_u32(&r);
        struct rec_type scratch;

        memset(&scratch, 0, sizeof(scratch));
        if( r.bad || type < 0 || type >= CP_TYPE_COUNT || !type_read(&r, &scratch) )
        {
            type_free(&scratch);
            r.bad = 1;
            break;
        }
        type_free(&g_prev[type]);
        g_prev[type] = scratch;
        g_prev[type].present = 1;
    }
    if( r.bad )
    {
        printf("torirspack: %s does not read back: every config type is packed whole\n",
               previous_path);
        for( int t = 0; t < CP_TYPE_COUNT; t++ )
            type_free(&g_prev[t]);
    }
    free(bytes);
}

int
cp_records_end(const char* path)
{
    return cp_records_end_keep(path, 0);
}

int
cp_records_end_keep(
    const char* path,
    int keep)
{
    int ok = 1;

    if( (path || keep == 1) && g_started )
    {
        for( int t = 0; t < CP_TYPE_COUNT; t++ )
        {
            if( g_plan[t].made && g_cur[t].present )
                type_finish(t);
            /* A type this build did not pack read the files it read last time. */
            if( !g_cur[t].present && g_prev[t].present )
            {
                g_cur[t] = g_prev[t];
                memset(&g_prev[t], 0, sizeof(g_prev[t]));
            }
        }
    }
    if( path && g_started )
    {
        char fresh[1400];
        FILE* f;
        uint32_t count = 0;

        for( int t = 0; t < CP_TYPE_COUNT; t++ )
            count += g_cur[t].present ? 1 : 0;
        snprintf(fresh, sizeof(fresh), "%s.new", path);
        cp_track_suspend();
        f = fopen(fresh, "wb");
        ok = f && fwrite(REC_MAGIC, 1, 8, f) == 8 && w_u32(f, count);
        for( int t = 0; ok && t < CP_TYPE_COUNT; t++ )
        {
            if( g_cur[t].present )
                ok = type_write(f, t, &g_cur[t]);
        }
        if( f && fclose(f) != 0 )
            ok = 0;
        remove(path);
        if( !ok || rename(fresh, path) != 0 )
        {
            remove(fresh);
            ok = 0;
        }
        cp_track_resume();
    }
    /* Kept: this build's index is the next one's previous, in memory; or
     * (`keep` 2, a build that failed) the previous build's stays. */
    g_held = keep != 0 && g_started;
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        if( keep == 2 )
        {
            type_free(&g_cur[t]);
        }
        else if( g_held )
        {
            type_free(&g_prev[t]);
            g_prev[t] = g_cur[t];
            memset(&g_cur[t], 0, sizeof(g_cur[t]));
        }
        else
        {
            type_free(&g_prev[t]);
            type_free(&g_cur[t]);
        }
        set_free(&g_plan[t].planned);
        free(g_plan[t].old_ids);
        memset(&g_plan[t], 0, sizeof(g_plan[t]));
    }
    g_started = 0;
    return ok;
}

/* ---- the gate: the half's unit, but for the type's own files ------------- */

static int
own_file(
    struct CP_Ctx* ctx,
    int type,
    const char* path)
{
    const char* found[CP_PACK_MAX_SOURCES];
    int count = cp_walk_find(&ctx->walk, cp_type(type)->name, found, CP_PACK_MAX_SOURCES);
    const char* base = path;
    char names[200];

    for( const char* c = path; *c; c++ )
    {
        if( *c == '/' || *c == '\\' )
            base = c + 1;
    }
    snprintf(names, sizeof(names), "%s.names", cp_type(type)->name);
    if( strcmp(base, names) == 0 )
        return 1;
    for( int i = 0; i < count; i++ )
    {
        if( strcmp(found[i], path) == 0 )
            return 1;
    }
    for( int i = 0; i < g_prev[type].file_count; i++ )
    {
        if( strcmp(g_prev[type].files[i].path, path) == 0 )
            return 1;
    }
    return 0;
}

void
cp_records_want(
    struct CP_Ctx* ctx,
    int type,
    const struct CP_Unit* previous)
{
    char own_names[64];
    char own_ours[64];
    const char* why = NULL;

    assert(ctx);
    assert(type >= 0);
    assert(type < CP_TYPE_COUNT);
    g_plan[type].want = 0;
    g_plan[type].was_delta = 0;
    if( !g_started )
        return;
    if( !previous )
    {
        if( getenv("TORIRSPACK_REUSE_WHY") )
            fprintf(stderr, "torirspack: reuse: %s packed whole: no unit to follow\n",
                    cp_type(type)->name);
        return;
    }
    snprintf(own_names, sizeof(own_names), "@Pnames:%d", type);
    snprintf(own_ours, sizeof(own_ours), "@Pours:%d", type);
    if( !g_prev[type].present )
        why = "the previous build kept no record index for it";
    else if( ctx->defaults_error )
        why = "--defaults=error";
    for( int i = 0; !why && i < previous->reads.count; i++ )
    {
        const struct CP_Read* read = &previous->reads.reads[i];
        const char* path = read->path;

        if( path[0] == '@' )
        {
            /* @line: its statement line, which the caller holds to its own. */
            if( strncmp(path, "@W", 2) == 0 || strcmp(path, "@records") == 0 ||
                strncmp(path, "@K", 2) == 0 || strcmp(path, own_names) == 0 ||
                strcmp(path, "@line") == 0 )
                continue;
            /* A pure client asks no record's client membership of its names. */
            if( ctx->client_pure && strcmp(path, own_ours) == 0 )
                continue;
            if( strcmp(path, "@M") == 0 )
                why = "it minted a name";
            else if( strcmp(path, "@N") == 0 )
            {
                if( read->size != 0 || read->content != 0 )
                    why = "it left names unresolved or records unclaimed";
            }
            else if( !cp_type_unit_same(ctx, read) )
                why = path;
            continue;
        }
        if( read->kind == CP_READ_FILE && own_file(ctx, type, path) )
            continue;
        if( !cp_read_same(read) )
            why = path;
    }
    if( why )
    {
        if( getenv("TORIRSPACK_REUSE_WHY") )
            fprintf(stderr, "torirspack: reuse: %s packed whole: %s\n", cp_type(type)->name, why);
        return;
    }
    g_plan[type].want = 1;
}

/* ---- the plan ------------------------------------------------------------- */

static void
plan_names_of(
    struct rec_plan* plan,
    const struct rec_file* f)
{
    for( int b = 0; b < f->block_count; b++ )
        set_add(&plan->planned, f->blocks[b].name);
}

/* The planned blocks' text, in file order: read from the recorded offsets of
 * an unchanged file, cut from the bytes of one read whole. */
static int
plan_text(
    struct rec_plan* plan,
    struct rec_file* f)
{
    FILE* in = NULL;
    size_t capacity = 0;
    int ok = 1;

    f->dsize = 0;
    free(f->dtext);
    f->dtext = NULL;
    for( int b = 0; ok && b < f->block_count; b++ )
    {
        const struct rec_block* block = &f->blocks[b];
        size_t need;

        if( !set_has(&plan->planned, block->name) )
            continue;
        need = f->dsize + block->length + 2;
        if( need > capacity )
        {
            capacity = need * 2;
            f->dtext = realloc(f->dtext, capacity);
            assert(f->dtext);
        }
        if( f->bytes )
        {
            if( block->offset + block->length > f->size )
                ok = 0;
            else
                memcpy(f->dtext + f->dsize, f->bytes + block->offset, block->length);
        }
        else
        {
            if( !in )
            {
                cp_track_suspend();
                in = fopen(f->path, "rb");
                cp_track_resume();
                if( !in )
                {
                    ok = 0;
                    break;
                }
            }
            ok = fseek(in, (long)block->offset, SEEK_SET) == 0 &&
                 fread(f->dtext + f->dsize, 1, block->length, in) == block->length;
        }
        if( !ok )
            break;
        f->dsize += block->length;
        /* The last block of a file may end without a newline. */
        if( block->length == 0 || f->dtext[f->dsize - 1] != '\n' )
            f->dtext[f->dsize++] = '\n';
        f->dtext[f->dsize] = '\0';
    }
    if( in )
        fclose(in);
    return ok;
}

static void
plan_make(
    struct CP_Ctx* ctx,
    int type,
    const char* const* found,
    int found_count)
{
    struct rec_plan* plan = &g_plan[type];
    struct rec_type* cur = &g_cur[type];
    struct rec_type* prev = &g_prev[type];
    const char* why = NULL;
    int last = -1;
    uint8_t* matched = calloc((size_t)prev->file_count + 1, 1);

    assert(matched);
    plan->made = 1;
    type_free(cur);
    cur->present = 1;
    cur->file_count = found_count;
    cur->files = calloc((size_t)found_count + 1, sizeof(*cur->files));
    assert(cur->files);
    if( !prev->present )
        why = "no record index";
    else if( prev->rank_multi )
        why = "its merge learns a list key above the export";
    for( int i = 0; i < found_count; i++ )
    {
        struct rec_file* f = &cur->files[i];
        const struct rec_file* pf = NULL;
        int at = -1;

        f->path = dup_str(found[i]);
        for( int k = 0; k < prev->file_count; k++ )
        {
            if( !matched[k] && strcmp(prev->files[k].path, found[i]) == 0 )
            {
                pf = &prev->files[k];
                at = k;
                break;
            }
        }
        if( pf )
        {
            matched[at] = 1;
            if( at < last )
                why = "its files are in another order";
            last = at;
        }
        if( pf )
        {
            struct CP_Read read = pf->read;

            read.path = f->path;
            if( cp_read_same(&read) )
            {
                file_copy_index(f, pf);
                continue;
            }
        }
        /* Read whole: it moved, or no build indexed it. */
        f->bytes = read_whole(found[i], &f->size);
        cp_read_describe_file(found[i], &f->read);
        if( !f->bytes )
        {
            why = "a file does not read";
            continue;
        }
        file_scan(f, f->bytes, f->size);
        if( i == 0 )
            why = why ? why : "the export moved";
        if( why )
            continue;
        /* A file that does not parse is the whole pack's to report. */
        {
            struct CP_ConfigFile check;
            int parsed = cp_config_file_load_memory(&check, f->bytes, f->size, found[i]);

            cp_config_file_free(&check);
            if( !parsed )
            {
                why = "a file does not parse";
                continue;
            }
        }
        if( !pf )
        {
            plan_names_of(plan, f);
            continue;
        }
        /* The blocks that came, went, or whose bytes moved. */
        {
            struct rec_set old_names;
            struct rec_set new_names;

            memset(&old_names, 0, sizeof(old_names));
            memset(&new_names, 0, sizeof(new_names));
            for( int b = 0; b < f->block_count; b++ )
                set_add(&new_names, f->blocks[b].name);
            for( int b = 0; b < pf->block_count; b++ )
            {
                set_add(&old_names, pf->blocks[b].name);
                if( !set_has(&new_names, pf->blocks[b].name) )
                    set_add(&plan->planned, pf->blocks[b].name);
            }
            for( int b = 0; b < f->block_count; b++ )
            {
                int same = 0;

                if( set_has(&old_names, f->blocks[b].name) )
                {
                    for( int k = 0; k < pf->block_count && !same; k++ )
                        same = pf->blocks[k].hash == f->blocks[b].hash &&
                               strcmp(pf->blocks[k].name, f->blocks[b].name) == 0;
                }
                if( !same )
                    set_add(&plan->planned, f->blocks[b].name);
            }
            set_free(&old_names);
            set_free(&new_names);
        }
    }
    for( int k = 0; !why && k < prev->file_count; k++ )
    {
        if( !matched[k] )
            plan_names_of(plan, &prev->files[k]);
    }
    free(matched);
    if( !why && (found_count == 0 || !cur->files[0].learned) )
        why = "the export's keys were not learnt";
    if( !why )
    {
        /* `[default]` is the type's, not a record's: always packed again. */
        set_add(&plan->planned, "default");
        /* A record whose id moved, and one whose encoding asked for a planned
         * record's name (its id is in its bytes). */
        for( int i = 0; i < prev->name_count; i++ )
        {
            if( name_id_quiet(ctx, type, prev->names[i]) != prev->ids[i] )
                set_add(&plan->planned, prev->names[i]);
        }
        plan->old_ids = calloc((size_t)prev->name_count + 1, sizeof(int32_t));
        assert(plan->old_ids);
        for( int pass = 0; pass < 2; pass++ )
        {
            plan->old_id_count = 0;
            for( int i = 0; i < prev->name_count; i++ )
            {
                if( prev->ids[i] >= 0 && set_has(&plan->planned, prev->names[i]) )
                    plan->old_ids[plan->old_id_count++] = prev->ids[i];
            }
            if( pass == 1 )
                break;
            for( int i = 0; i < prev->ref_count; i++ )
            {
                const char* b = prev->refs[i].b;

                if( b[0] == '#' ? cp_records_planned_id(type, atoi(b + 1))
                                : set_has(&plan->planned, b) )
                    set_add(&plan->planned, prev->refs[i].a);
            }
        }
        for( int i = 0; !why && i < found_count; i++ )
        {
            if( !plan_text(plan, &cur->files[i]) )
                why = "a file's recorded blocks do not read back";
        }
    }
    plan->ok = why == NULL;
    if( why && getenv("TORIRSPACK_REUSE_WHY") )
        fprintf(stderr, "torirspack: reuse: %s packed whole: %s\n", cp_type(type)->name, why);
    if( plan->ok )
        printf("  %-11s %d record(s) packed again, the rest taken from the previous build\n",
               cp_type(type)->name, plan->planned.count);
}

int
cp_records_type_begin(
    struct CP_Ctx* ctx,
    int type,
    const char* const* found,
    int found_count,
    int client_half)
{
    struct rec_plan* plan;

    assert(ctx);
    assert(type >= 0);
    assert(type < CP_TYPE_COUNT);
    if( !g_started )
        return 0;
    plan = &g_plan[type];
    if( !plan->made )
        plan_make(ctx, type, found, found_count);
    else
    {
        /* Both halves walk the same files. */
        assert(g_cur[type].file_count == found_count);
    }
    plan->delta_now = plan->want && plan->ok;
    plan->want = 0;
    plan->was_delta = plan->delta_now;
    plan->multi_at_begin = g_rank_multi;
    if( client_half )
    {
        plan->client_packed = 1;
        plan->client_delta = plan->delta_now;
        /* The hits of the records packed again are made anew. */
        g_hit_type = type;
    }
    else
    {
        plan->server_packed = 1;
        plan->server_delta = plan->delta_now;
    }
    return plan->delta_now;
}

int
cp_records_was_delta(int type)
{
    assert(type >= 0);
    assert(type < CP_TYPE_COUNT);
    return g_started && g_plan[type].was_delta;
}

int
cp_records_unsafe(int type)
{
    struct rec_plan* plan;

    assert(type >= 0);
    assert(type < CP_TYPE_COUNT);
    plan = &g_plan[type];
    if( !g_started || !plan->delta_now || g_rank_multi == plan->multi_at_begin )
        return 0;
    /* The merge of the planned records learnt a list key above the export:
     * a merge of every record would have treated the later ones with it. */
    printf("  %-11s the planned records teach the merge a list key: packed whole\n",
           cp_type(type)->name);
    plan->ok = 0;
    plan->delta_now = 0;
    plan->was_delta = 0;
    plan->client_delta = 0;
    plan->server_delta = 0;
    return 1;
}

int
cp_records_load(
    int type,
    int delta,
    int i,
    const char* path,
    struct CP_ConfigFile* layer)
{
    struct rec_file* f;

    assert(path);
    assert(layer);
    if( !g_started || !g_plan[type].made )
    {
        assert(!delta);
        return cp_config_file_load(layer, path);
    }
    assert(i >= 0);
    assert(i < g_cur[type].file_count);
    f = &g_cur[type].files[i];
    assert(strcmp(f->path, path) == 0);
    cp_track_note(CP_READ_FILE, path);
    if( delta )
        return cp_config_file_load_memory(layer, f->dtext ? f->dtext : "", f->dsize, path);
    {
        size_t size = 0;
        char* owned = NULL;
        const char* bytes = f->bytes;
        int ok;

        if( !bytes )
        {
            owned = read_whole(path, &size);
            if( !owned )
            {
                fprintf(stderr, "cachepack: cannot open %s\n", path);
                return 0;
            }
            bytes = owned;
        }
        else
            size = f->size;
        ok = cp_config_file_load_memory(layer, bytes, size, path);
        if( ok && i == 0 && !f->learned )
            file_learn(f, layer);
        free(owned);
        return ok;
    }
}

void
cp_records_seed(
    int type,
    struct CP_MergeSet* set)
{
    const struct rec_file* f;

    assert(set);
    assert(g_started);
    assert(g_cur[type].file_count > 0);
    f = &g_cur[type].files[0];
    assert(f->learned);
    cp_merge_seed(set, f->seen0, f->seen0_count, f->multi, f->multi_count);
}

int
cp_records_planned(
    int type,
    const char* name)
{
    assert(name);
    return set_has(&g_plan[type].planned, name);
}

int
cp_records_planned_id(
    int type,
    int id)
{
    const struct rec_plan* plan = &g_plan[type];

    for( int i = 0; i < plan->old_id_count; i++ )
    {
        if( plan->old_ids[i] == id )
            return 1;
    }
    return 0;
}

static int
key_compare(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

void
cp_records_replay_hits(
    struct CP_Ctx* ctx,
    int type)
{
    const struct rec_type* prev = &g_prev[type];

    assert(ctx);
    if( !ctx->client_keys_on )
        return;
    for( int i = 0; i < prev->hit_count; i++ )
    {
        const char* want = prev->hits[i].b;
        char* const* found;

        if( set_has(&g_plan[type].planned, prev->hits[i].a) )
            continue;
        found = bsearch(&want, ctx->client_keys, (size_t)ctx->client_key_count,
                        sizeof(*ctx->client_keys), key_compare);
        if( found )
            ctx->client_key_hits[found - ctx->client_keys] = 1;
    }
}

void
cp_records_carry_reads(
    const struct CP_Unit* previous,
    struct CP_ReadSet* own)
{
    assert(previous);
    assert(own);
    for( int i = 0; i < previous->reads.count; i++ )
    {
        const struct CP_Read* read = &previous->reads.reads[i];

        if( strncmp(read->path, "@L", 2) == 0 || strncmp(read->path, "@Passet:", 8) == 0 ||
            strncmp(read->path, "@Pnames:", 8) == 0 )
            cp_read_set_add(own, read);
    }
}

void
cp_records_current(
    int type,
    const char* name)
{
    g_cur_type = name ? type : -1;
    g_cur_name = name;
}

void
cp_records_note_hit(
    const char* name,
    const char* entry)
{
    struct rec_type* t;

    if( !g_started || g_hit_type < 0 )
        return;
    t = &g_cur[g_hit_type];
    pair_push(&t->hits, &t->hit_count, &t->hit_capacity, name, entry);
}

void
cp_records_note_own_lookup(
    int type,
    int id,
    const char* name)
{
    struct rec_type* t;
    char by_id[32];

    if( !g_started || type != g_cur_type || !g_cur_name )
        return;
    /* By id (cp_name_get): "#<id>". */
    if( !name )
    {
        snprintf(by_id, sizeof(by_id), "#%d", id);
        name = by_id;
    }
    else if( strcmp(name, g_cur_name) == 0 )
        return;
    t = &g_cur[type];
    pair_push(&t->refs, &t->ref_count, &t->ref_capacity, g_cur_name, name);
}

void
cp_records_note_rank_multi(void)
{
    g_rank_multi++;
}

void
cp_records_note_default(void)
{
    struct rec_type* t;

    if( !g_started || g_cur_type < 0 || !g_cur_name )
        return;
    t = &g_cur[g_cur_type];
    pair_push(&t->defs, &t->def_count, &t->def_capacity, g_cur_name, "");
}

void
cp_records_replay_defaults(
    struct CP_Ctx* ctx,
    int type)
{
    const struct rec_type* prev = &g_prev[type];

    assert(ctx);
    for( int i = 0; i < prev->def_count; i++ )
    {
        if( !set_has(&g_plan[type].planned, prev->defs[i].a) )
            ctx->defaults_used++;
    }
}

static int
pair_compare(
    const void* a,
    const void* b)
{
    const struct rec_pair* x = a;
    const struct rec_pair* y = b;
    int c = strcmp(x->a, y->a);

    return c ? c : strcmp(x->b, y->b);
}

/* Sorted and deduplicated, and only pairs whose record still exists. */
static void
pairs_tidy(
    struct rec_pair* items,
    int* count,
    const struct rec_set* names)
{
    int out = 0;

    if( *count > 1 )
        qsort(items, (size_t)*count, sizeof(*items), pair_compare);
    for( int i = 0; i < *count; i++ )
    {
        if( (out > 0 && pair_compare(&items[out - 1], &items[i]) == 0) ||
            !set_has(names, items[i].a) )
        {
            free(items[i].a);
            free(items[i].b);
            continue;
        }
        items[out++] = items[i];
    }
    *count = out;
}

void
cp_records_type_end(
    struct CP_Ctx* ctx,
    int type)
{
    struct rec_plan* plan;
    struct rec_type* cur;
    struct rec_set names;

    assert(ctx);
    if( !g_started || !g_plan[type].made )
        return;
    plan = &g_plan[type];
    cur = &g_cur[type];
    g_hit_type = -1;
    cp_records_current(type, NULL);
    if( g_rank_multi != plan->multi_at_begin && !plan->delta_now )
        cur->rank_multi = 1;
    memset(&names, 0, sizeof(names));
    for( int i = 0; i < cur->file_count; i++ )
    {
        for( int b = 0; b < cur->files[i].block_count; b++ )
            set_add(&names, cur->files[i].blocks[b].name);
    }
    if( !plan->names_done )
    {
        plan->names_done = 1;
        cur->name_count = 0;
        cur->names = calloc((size_t)names.count + 1, sizeof(char*));
        cur->ids = calloc((size_t)names.count + 1, sizeof(int32_t));
        assert(cur->names);
        assert(cur->ids);
        for( uint32_t s = 0; names.slots && s <= names.mask; s++ )
        {
            if( !names.slots[s] )
                continue;
            cur->names[cur->name_count] = dup_str(names.slots[s]);
            cur->ids[cur->name_count] = name_id_quiet(ctx, type, names.slots[s]);
            cur->name_count++;
        }
    }
    plan->delta_now = 0;
    set_free(&names);
}

/* Before writing: the hits and references the type's records stand on now. */
static void
type_finish(int type)
{
    struct rec_plan* plan = &g_plan[type];
    struct rec_type* cur = &g_cur[type];
    struct rec_type* prev = &g_prev[type];
    struct rec_set names;

    memset(&names, 0, sizeof(names));
    for( int i = 0; i < cur->name_count; i++ )
        set_add(&names, cur->names[i]);
    /* Hits are exact: the client half's own, and the previous build's for the
     * records it did not pack again (all of them when it packed none). */
    for( int i = 0; prev->present && i < prev->hit_count; i++ )
    {
        if( !plan->client_packed ||
            (plan->client_delta && !set_has(&plan->planned, prev->hits[i].a)) )
            pair_push(&cur->hits, &cur->hit_count, &cur->hit_capacity, prev->hits[i].a,
                      prev->hits[i].b);
    }
    /* So are the records that leave a field to a default (the server half's). */
    for( int i = 0; prev->present && i < prev->def_count; i++ )
    {
        if( !plan->server_packed ||
            (plan->server_delta && !set_has(&plan->planned, prev->defs[i].a)) )
            pair_push(&cur->defs, &cur->def_count, &cur->def_capacity, prev->defs[i].a, "");
    }
    pairs_tidy(cur->defs, &cur->def_count, &names);
    /* References are a superset: a half packed whole sees only its own
     * encoder's, and one more reference only plans one more record. */
    for( int i = 0; prev->present && i < prev->ref_count; i++ )
        pair_push(&cur->refs, &cur->ref_count, &cur->ref_capacity, prev->refs[i].a,
                  prev->refs[i].b);
    pairs_tidy(cur->hits, &cur->hit_count, &names);
    pairs_tidy(cur->refs, &cur->ref_count, &names);
    set_free(&names);
    /* The whole files' bytes are not kept past the build. */
    for( int i = 0; i < cur->file_count; i++ )
    {
        free(cur->files[i].bytes);
        cur->files[i].bytes = NULL;
        free(cur->files[i].dtext);
        cur->files[i].dtext = NULL;
    }
}
