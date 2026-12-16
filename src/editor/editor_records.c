/*
 * Where a record is, from the open revconfig's lists (editor_records.h).
 */
#include "editor_records.h"
#include "editor_worldfile.h"

#include "editor_alloc.h"
#include "mem/torirs_mem.h"
#include "rscache_nameids.h"

#include <assert.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <windows.h>
static void
rec_yield(void)
{
    Sleep(0);
}
#else
#include <sched.h>
static void
rec_yield(void)
{
    sched_yield();
}
#endif

/* cachepack's cp_types.c, in its order. */
static const char* const k_types[EDITOR_RECORDS_TYPE_COUNT] = {
    "underlay", "overlay", "idk",  "inv",      "loc",       "enum",   "npc",        "obj",   "param", "seq",
    "spotanim", "varbit",  "varp", "varc",     "hitsplat",  "healthbar", "struct",  "mapelement", "dbrow", "dbtable",
};

struct rec_file
{
    char* rel;
    int64_t mtime;
    int64_t size;
    int rank;
    /* Its headers are not in the index yet (new, or written since). */
    int dirty;
};

/* A file another revconfig's list of the type names too: `by` 1 the
 * revision's list, 2 another world's (both when both do). */
struct rec_other
{
    char* rel;
    int by;
};

struct rec_entry
{
    char* name;
    int file;
    int line;
};

struct rec_type
{
    /* The list's stamp; -1 = read it again. */
    int64_t list_mtime;
    int64_t list_size;
    int loaded;
    struct rec_file* files;
    int file_count;
    /* Built on the first question about a record of the type. */
    int indexed;
    struct rec_entry* entries;
    int entry_count;
    int entry_capacity;
    int sorted;
    /* What the other revconfigs' lists of the type name, sorted by path, and
     * their stamp: who else builds a file is the lists' to say, never a
     * folder's. */
    struct rec_other* others;
    int other_count;
    int64_t others_stamp;
};

/* The catalog's verify build reads the lists from its own thread
 * (Editor_RecordsSnapshotTake): every entry point holds this. */
static volatile char g_rec_lock;

static void
rec_lock(void)
{
    while( __atomic_test_and_set(&g_rec_lock, __ATOMIC_ACQUIRE) )
        rec_yield();
}

static void
rec_unlock(void)
{
    __atomic_clear(&g_rec_lock, __ATOMIC_RELEASE);
}

struct rec_ctx
{
    char content_dir[1024];
    /* The lists' folder (pack/<label>), the revision, the world ("" on a
     * revision): the open revconfig's, or one a caller names (the links of a
     * world). */
    char label[128];
    char rev[128];
    char world[128];
    struct rec_type types[EDITOR_RECORDS_TYPE_COUNT];
    unsigned used;
    /* The other revconfigs (pack/<name>/ but this one's), read again when
     * pack/ changes. */
    char (*peers)[128];
    int peer_count;
    int64_t pack_mtime;
};

/* A few revconfigs' lookups are kept (the open one, and a world the links
 * were built for); the one asked last is g_cur. */
#define REC_CTX_MAX 4
static struct rec_ctx g_ctxs[REC_CTX_MAX];
static unsigned g_ctx_clock;
static struct rec_ctx* g_cur = &g_ctxs[0];
#define g_rec (*g_cur)

/* ---- types --------------------------------------------------------------- */

const char*
Editor_RecordsTypeName(int type)
{
    assert(type >= 0);
    assert(type < EDITOR_RECORDS_TYPE_COUNT);
    return k_types[type];
}

int
Editor_RecordsType(
    const char* name,
    size_t length)
{
    assert(name);
    for( int t = 0; t < EDITOR_RECORDS_TYPE_COUNT; t++ )
        if( strlen(k_types[t]) == length && memcmp(k_types[t], name, length) == 0 )
            return t;
    return -1;
}

int
Editor_RecordsTypeOfPath(const char* rel)
{
    const char* slash;
    const char* dot;

    assert(rel);
    slash = strrchr(rel, '/');
    dot = strrchr(rel, '.');
    if( !dot || (slash && dot < slash) )
        return -1;
    return Editor_RecordsType(dot + 1, strlen(dot + 1));
}

int
Editor_RecordsTypeOfList(const char* rel)
{
    static const char k_ext[] = ".packsources";
    size_t const length = strlen(rel);
    const char* slash;

    assert(rel);
    if( strncmp(rel, "pack/", 5) != 0 || length <= sizeof(k_ext) - 1
        || strcmp(rel + length - (sizeof(k_ext) - 1), k_ext) != 0 )
        return -1;
    slash = strrchr(rel, '/');
    return Editor_RecordsType(slash + 1, (size_t)(rel + length - (sizeof(k_ext) - 1) - (slash + 1)));
}

/* ---- paths --------------------------------------------------------------- */

int
Editor_RecordsIsDump(const char* rel)
{
    const char* type = Editor_WorldFileDumpType(rel);

    return type && Editor_RecordsType(type, strlen(type)) >= 0;
}

int
Editor_RecordsIsBase(
    const char* rel,
    int rank)
{
    assert(rel);
    (void)rel;
    return rank <= 2;
}

int
Editor_RecordsIsExport(const char* rel)
{
    const char* type = Editor_WorldFileExportType(rel);

    return type && Editor_RecordsType(type, strlen(type)) >= 0;
}

/* ---- the context: which tree, which lists -------------------------------- */

static void
rec_type_clear(struct rec_type* type)
{
    for( int i = 0; i < type->file_count; i++ )
        ToriMem_Free(ToriMem_Editor(), type->files[i].rel);
    ToriMem_Free(ToriMem_Editor(), type->files);
    for( int i = 0; i < type->entry_count; i++ )
        ToriMem_Free(ToriMem_Editor(), type->entries[i].name);
    ToriMem_Free(ToriMem_Editor(), type->entries);
    for( int i = 0; i < type->other_count; i++ )
        ToriMem_Free(ToriMem_Editor(), type->others[i].rel);
    ToriMem_Free(ToriMem_Editor(), type->others);
    memset(type, 0, sizeof(*type));
}

static void
rec_reset(struct rec_ctx* ctx)
{
    for( int t = 0; t < EDITOR_RECORDS_TYPE_COUNT; t++ )
        rec_type_clear(&ctx->types[t]);
    ToriMem_Free(ToriMem_Editor(), ctx->peers);
    memset(ctx, 0, sizeof(*ctx));
}

void
Editor_RecordsReset(void)
{
    rec_lock();
    for( int i = 0; i < REC_CTX_MAX; i++ )
        rec_reset(&g_ctxs[i]);
    rec_unlock();
}

/* Make the lookup of (tree, lists, revision, world) the current one. */
static void
rec_select(
    const char* content_dir,
    const char* label,
    const char* rev,
    const char* world)
{
    struct rec_ctx* oldest = &g_ctxs[0];

    for( int i = 0; i < REC_CTX_MAX; i++ )
    {
        struct rec_ctx* ctx = &g_ctxs[i];
        if( strcmp(ctx->content_dir, content_dir) == 0 && strcmp(ctx->label, label) == 0 && strcmp(ctx->rev, rev) == 0
            && strcmp(ctx->world, world) == 0 )
        {
            ctx->used = ++g_ctx_clock;
            g_cur = ctx;
            return;
        }
        if( ctx->used < oldest->used )
            oldest = ctx;
    }
    rec_reset(oldest);
    snprintf(oldest->content_dir, sizeof(oldest->content_dir), "%s", content_dir);
    snprintf(oldest->label, sizeof(oldest->label), "%s", label);
    snprintf(oldest->rev, sizeof(oldest->rev), "%s", rev);
    snprintf(oldest->world, sizeof(oldest->world), "%s", world);
    oldest->used = ++g_ctx_clock;
    g_cur = oldest;
}

/* The revconfig whose lists are read, its revision and its world; a change
 * starts the lookup over. 0 when the tree names no revision and no
 * revconfig is open. */
const char*
Editor_RecordsWorld(void)
{
    const char* pack = Editor_AllocPackRevconfig();

    /* A labelled revision (osrs1 has a folder of its own, so the alloc names
     * it as a world) is a revision: its own folders are the base. */
    if( pack && pack[0] && Editor_AllocIsLabelledRevision(Editor_AllocPackRevconfigLabel()) )
        return NULL;
    return Editor_AllocActiveWorld();
}

static int
rec_context(const char* content_dir)
{
    char label[128] = "";
    char rev[128] = "";
    const char* world = Editor_RecordsWorld();
    const char* pack = Editor_AllocPackRevconfig();

    assert(content_dir);
    (void)RSCache_TreeRev(content_dir, rev, sizeof(rev));
    if( pack && pack[0] )
    {
        snprintf(label, sizeof(label), "%s", Editor_AllocPackRevconfigLabel());
        /* A labelled revision open on its own: its own folders are the base. */
        if( !world )
            snprintf(rev, sizeof(rev), "%s", label);
    }
    else
        snprintf(label, sizeof(label), "%s", rev);
    if( !label[0] || !rev[0] )
        return 0;
    rec_select(content_dir, label, rev, world ? world : "");
    return 1;
}

int
Editor_RecordsRevision(
    const char* content_dir,
    char* out,
    size_t out_size)
{
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    rec_lock();
    if( rec_context(content_dir) && strlen(g_rec.rev) < out_size )
        snprintf(out, out_size, "%s", g_rec.rev);
    rec_unlock();
    return out[0] != '\0';
}

static int
rec_stat(
    const char* rel,
    int64_t* mtime,
    int64_t* size)
{
    char path[2048];
    struct stat st;

    snprintf(path, sizeof(path), "%s/%s", g_rec.content_dir, rel);
    if( stat(path, &st) != 0 || !S_ISREG(st.st_mode) )
        return 0;
    *mtime = (int64_t)st.st_mtime;
    *size = (int64_t)st.st_size;
    return 1;
}

static char*
rec_read(
    const char* rel,
    size_t* out_length)
{
    char path[2048];
    FILE* file;
    long size;
    char* text;

    *out_length = 0;
    snprintf(path, sizeof(path), "%s/%s", g_rec.content_dir, rel);
    file = fopen(path, "rb");
    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return NULL;
    }
    text = ToriMem_Alloc(ToriMem_Editor(), (size_t)size + 1);
    assert(text);
    *out_length = fread(text, 1, (size_t)size, file);
    text[*out_length] = '\0';
    fclose(file);
    return text;
}

/* ---- who else builds a file: the other revconfigs' lists ---------------- */

/* The other revconfigs: every folder of pack/ but the open one's (a
 * revision's, a world's), re-read when pack/ changes. */
static void
rec_peers(void)
{
    char path[1200];
    struct stat st;
    DIR* dir;
    struct dirent* entry;
    int capacity = 0;

    snprintf(path, sizeof(path), "%s/pack", g_rec.content_dir);
    if( stat(path, &st) != 0 )
    {
        g_rec.peer_count = 0;
        g_rec.pack_mtime = -1;
        return;
    }
    if( g_rec.peers && g_rec.pack_mtime == (int64_t)st.st_mtime )
        return;
    ToriMem_Free(ToriMem_Editor(), g_rec.peers);
    g_rec.peers = NULL;
    g_rec.peer_count = 0;
    g_rec.pack_mtime = (int64_t)st.st_mtime;
    dir = opendir(path);
    while( dir && (entry = readdir(dir)) != NULL )
    {
        if( entry->d_name[0] == '.' || strcmp(entry->d_name, g_rec.label) == 0
            || strlen(entry->d_name) >= sizeof(g_rec.peers[0]) )
            continue;
        if( g_rec.peer_count == capacity )
        {
            capacity = capacity ? capacity * 2 : 8;
            g_rec.peers = ToriMem_Realloc(ToriMem_Editor(), g_rec.peers, sizeof(*g_rec.peers) * (size_t)capacity);
            assert(g_rec.peers);
        }
        snprintf(g_rec.peers[g_rec.peer_count++], sizeof(g_rec.peers[0]), "%s", entry->d_name);
    }
    if( dir )
        closedir(dir);
    if( !g_rec.peers )
    {
        /* "Read, none": remembered as an empty allocation. */
        g_rec.peers = ToriMem_Alloc(ToriMem_Editor(), sizeof(*g_rec.peers));
        assert(g_rec.peers);
    }
}

/* The stamp of the other revconfigs' lists of type `t`. */
static int64_t
rec_others_stamp(int t)
{
    int64_t stamp = 1469598103934665603LL;

    rec_peers();
    for( int p = 0; p < g_rec.peer_count; p++ )
    {
        char rel[400];
        int64_t mtime = -1;
        int64_t size = -1;

        snprintf(rel, sizeof(rel), "pack/%s/%s.packsources", g_rec.peers[p], k_types[t]);
        if( !rec_stat(rel, &mtime, &size) )
            continue;
        stamp = (stamp ^ (int64_t)p) * 1099511628211LL;
        stamp = (stamp ^ mtime) * 1099511628211LL;
        stamp = (stamp ^ size) * 1099511628211LL;
    }
    return stamp;
}

static int
rec_other_cmp(
    const void* a,
    const void* b)
{
    return strcmp(((const struct rec_other*)a)->rel, ((const struct rec_other*)b)->rel);
}

/* Read the other revconfigs' lists of type `t` into type->others. */
static void
rec_others_load(
    struct rec_type* type,
    int t)
{
    int capacity = 0;
    int kept = 0;

    for( int i = 0; i < type->other_count; i++ )
        ToriMem_Free(ToriMem_Editor(), type->others[i].rel);
    ToriMem_Free(ToriMem_Editor(), type->others);
    type->others = NULL;
    type->other_count = 0;
    rec_peers();
    for( int p = 0; p < g_rec.peer_count; p++ )
    {
        char rel[400];
        size_t length = 0;
        char* text;
        int const by = strcmp(g_rec.peers[p], g_rec.rev) == 0 ? 1 : 2;

        snprintf(rel, sizeof(rel), "pack/%s/%s.packsources", g_rec.peers[p], k_types[t]);
        text = rec_read(rel, &length);
        for( size_t at = 0; text && at < length; )
        {
            size_t end = at;
            size_t next;

            while( end < length && text[end] != '\n' )
                end++;
            next = end < length ? end + 1 : end;
            while( end > at && (text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '\t') )
                end--;
            if( end > at && text[at] != ';' && text[at] != '#' && !(text[at] == '/' && end > at + 1 && text[at + 1] == '/')
                && end - at < EDITOR_RECORDS_PATH_MAX )
            {
                if( type->other_count == capacity )
                {
                    capacity = capacity ? capacity * 2 : 64;
                    type->others
                        = ToriMem_Realloc(ToriMem_Editor(), type->others, sizeof(*type->others) * (size_t)capacity);
                    assert(type->others);
                }
                type->others[type->other_count].rel = ToriMem_Alloc(ToriMem_Editor(), end - at + 1);
                assert(type->others[type->other_count].rel);
                memcpy(type->others[type->other_count].rel, text + at, end - at);
                type->others[type->other_count].rel[end - at] = '\0';
                type->others[type->other_count].by = by;
                type->other_count++;
            }
            at = next;
        }
        ToriMem_Free(ToriMem_Editor(), text);
    }
    if( type->other_count > 1 )
        qsort(type->others, (size_t)type->other_count, sizeof(*type->others), rec_other_cmp);
    /* One entry a path, its `by` the union. */
    for( int i = 0; i < type->other_count; i++ )
    {
        if( kept > 0 && strcmp(type->others[kept - 1].rel, type->others[i].rel) == 0 )
        {
            type->others[kept - 1].by |= type->others[i].by;
            ToriMem_Free(ToriMem_Editor(), type->others[i].rel);
            continue;
        }
        type->others[kept++] = type->others[i];
    }
    type->other_count = kept;
}

/* Which other revconfigs' lists name `rel` (struct rec_other's `by`), 0 none. */
static int
rec_other_by(
    const struct rec_type* type,
    const char* rel)
{
    int lo = 0;
    int hi = type->other_count;

    while( lo < hi )
    {
        int const mid = lo + (hi - lo) / 2;
        int const c = strcmp(type->others[mid].rel, rel);
        if( c == 0 )
            return type->others[mid].by;
        if( c < 0 )
            lo = mid + 1;
        else
            hi = mid;
    }
    return 0;
}

static int
rec_rank(
    const struct rec_type* type,
    int t,
    const char* rel,
    int export_listed)
{
    int const by = rec_other_by(type, rel);

    (void)t;
    /* Who else builds the file, from the lists alone (never its folder): the
     * revision's list names it (0), another world's list does (2), or no
     * other list does: the open world's alone (1). On a revision every file
     * it lists is its own (0). On a tree whose lists still name the
     * revision's export (configs/<rev>/all.<type>, the records before they
     * had homes) a script file is a server section over it (3). */
    if( export_listed && Editor_WorldFileDocKey(rel) )
        return 3;
    if( !g_rec.world[0] || (by & 1) )
        return 0;
    if( by & 2 )
        return 2;
    return 1;
}

/* The list of type `t`, read again when its stamp moved. The index keeps
 * what it has of files still listed; a file new to the list is read on the
 * next question. */
static struct rec_type*
rec_list(int t)
{
    struct rec_type* type = &g_rec.types[t];
    char rel[400];
    int64_t mtime = -1;
    int64_t size = -1;
    struct rec_file* files = NULL;
    int count = 0;
    int capacity = 0;
    int export_listed = 0;
    char* text;
    size_t length;

    snprintf(rel, sizeof(rel), "pack/%s/%s.packsources", g_rec.label, k_types[t]);
    if( !rec_stat(rel, &mtime, &size) )
    {
        mtime = -1;
        size = -1;
    }
    {
        int64_t const others = rec_others_stamp(t);
        if( type->loaded && type->list_mtime == mtime && type->list_size == size && type->others_stamp == others )
            return type;
        rec_others_load(type, t);
        type->others_stamp = others;
    }
    text = mtime >= 0 ? rec_read(rel, &length) : NULL;
    for( size_t at = 0; text && at < length; )
    {
        size_t end = at;
        size_t next;

        while( end < length && text[end] != '\n' )
            end++;
        next = end < length ? end + 1 : end;
        while( end > at && (text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '\t') )
            end--;
        if( end > at && text[at] != ';' && text[at] != '#' && !(text[at] == '/' && end > at + 1 && text[at + 1] == '/')
            && end - at < EDITOR_RECORDS_PATH_MAX )
        {
            if( count == capacity )
            {
                capacity = capacity ? capacity * 2 : 64;
                files = ToriMem_Realloc(ToriMem_Editor(), files, sizeof(*files) * (size_t)capacity);
                assert(files);
            }
            memset(&files[count], 0, sizeof(files[count]));
            files[count].rel = ToriMem_Alloc(ToriMem_Editor(), end - at + 1);
            assert(files[count].rel);
            memcpy(files[count].rel, text + at, end - at);
            files[count].rel[end - at] = '\0';
            files[count].dirty = 1;
            files[count].mtime = -1;
            /* An export (configs/<rev>/all.<type>, every record of the type)
             * listed: the tree's records are not organized yet. */
            export_listed |= Editor_RecordsIsExport(files[count].rel);
            count++;
        }
        at = next;
    }
    ToriMem_Free(ToriMem_Editor(), text);
    for( int i = 0; i < count; i++ )
        files[i].rank = rec_rank(type, t, files[i].rel, export_listed);

    /* What the index has of a file still listed stays; the rest goes. */
    if( type->indexed )
    {
        int* moved = ToriMem_Alloc(ToriMem_Editor(), sizeof(*moved) * (size_t)(type->file_count + 1));
        int kept = 0;

        assert(moved);
        for( int i = 0; i < type->file_count; i++ )
        {
            moved[i] = -1;
            for( int j = 0; j < count && moved[i] < 0; j++ )
                if( strcmp(files[j].rel, type->files[i].rel) == 0 )
                {
                    moved[i] = j;
                    files[j].dirty = type->files[i].dirty;
                    files[j].mtime = type->files[i].mtime;
                    files[j].size = type->files[i].size;
                }
        }
        for( int e = 0; e < type->entry_count; e++ )
        {
            int const to = moved[type->entries[e].file];
            if( to < 0 )
            {
                ToriMem_Free(ToriMem_Editor(), type->entries[e].name);
                continue;
            }
            type->entries[e].file = to;
            type->entries[kept++] = type->entries[e];
        }
        type->entry_count = kept;
        type->sorted = 0;
        ToriMem_Free(ToriMem_Editor(), moved);
    }
    for( int i = 0; i < type->file_count; i++ )
        ToriMem_Free(ToriMem_Editor(), type->files[i].rel);
    ToriMem_Free(ToriMem_Editor(), type->files);
    type->files = files;
    type->file_count = count;
    type->list_mtime = mtime;
    type->list_size = size;
    type->loaded = 1;
    return type;
}

/* ---- the index ----------------------------------------------------------- */

static void
rec_entry_add(
    struct rec_type* type,
    const char* name,
    size_t length,
    int file,
    int line)
{
    if( type->entry_count == type->entry_capacity )
    {
        type->entry_capacity = type->entry_capacity ? type->entry_capacity * 2 : 1024;
        type->entries = ToriMem_Realloc(ToriMem_Editor(), type->entries, sizeof(*type->entries) * (size_t)type->entry_capacity);
        assert(type->entries);
    }
    type->entries[type->entry_count].name = ToriMem_Alloc(ToriMem_Editor(), length + 1);
    assert(type->entries[type->entry_count].name);
    memcpy(type->entries[type->entry_count].name, name, length);
    type->entries[type->entry_count].name[length] = '\0';
    type->entries[type->entry_count].file = file;
    type->entries[type->entry_count].line = line;
    type->entry_count++;
}

/* Read file `f`'s headers again: a `[name]` line, as the save finds a block
 * (editor_host_local.c cfg_block_extent). */
static void
rec_scan_file(
    struct rec_type* type,
    int f)
{
    struct rec_file* file = &type->files[f];
    int kept = 0;
    size_t length;
    char* text;
    int line = 0;

    for( int e = 0; e < type->entry_count; e++ )
    {
        if( type->entries[e].file == f )
        {
            ToriMem_Free(ToriMem_Editor(), type->entries[e].name);
            continue;
        }
        type->entries[kept++] = type->entries[e];
    }
    type->entry_count = kept;
    type->sorted = 0;
    file->dirty = 0;
    if( !rec_stat(file->rel, &file->mtime, &file->size) )
    {
        file->mtime = -1;
        file->size = -1;
        return;
    }
    text = rec_read(file->rel, &length);
    for( size_t at = 0; text && at < length; )
    {
        const char* newline = memchr(text + at, '\n', length - at);
        size_t stop = newline ? (size_t)(newline - text) : length;
        size_t content = stop;

        line++;
        if( content > at && text[content - 1] == '\r' )
            content--;
        if( content - at >= 3 && text[at] == '[' && text[content - 1] == ']' )
            rec_entry_add(type, text + at + 1, content - at - 2, f, line);
        at = newline ? stop + 1 : length;
    }
    ToriMem_Free(ToriMem_Editor(), text);
}

static const struct rec_type* g_sort_type;

static int
rec_entry_cmp(
    const void* a,
    const void* b)
{
    const struct rec_entry* x = a;
    const struct rec_entry* y = b;
    int c = strcmp(x->name, y->name);

    if( c != 0 )
        return c;
    if( g_sort_type->files[x->file].rank != g_sort_type->files[y->file].rank )
        return g_sort_type->files[x->file].rank < g_sort_type->files[y->file].rank ? -1 : 1;
    c = strcmp(g_sort_type->files[x->file].rel, g_sort_type->files[y->file].rel);
    if( c != 0 )
        return c;
    return x->line < y->line ? -1 : x->line > y->line;
}

/* Type `t` of the current lookup, indexed (rec_context or rec_select first). */
static struct rec_type*
rec_indexed(int t)
{
    struct rec_type* type;

    assert(t >= 0);
    assert(t < EDITOR_RECORDS_TYPE_COUNT);
    type = rec_list(t);
    type->indexed = 1;
    for( int f = 0; f < type->file_count; f++ )
        if( type->files[f].dirty )
            rec_scan_file(type, f);
    if( !type->sorted )
    {
        g_sort_type = type;
        if( type->entry_count > 1 )
            qsort(type->entries, (size_t)type->entry_count, sizeof(*type->entries), rec_entry_cmp);
        g_sort_type = NULL;
        type->sorted = 1;
    }
    return type;
}

/* The first entry named `name`, or -1. */
static int
rec_first(
    const struct rec_type* type,
    const char* name)
{
    int lo = 0;
    int hi = type->entry_count;

    while( lo < hi )
    {
        int const mid = lo + (hi - lo) / 2;
        if( strcmp(type->entries[mid].name, name) < 0 )
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < type->entry_count && strcmp(type->entries[lo].name, name) == 0 ? lo : -1;
}

static int
rec_where_current(
    int type_index,
    const char* name,
    struct Editor_RecordsPlace* out,
    int max)
{
    struct rec_type* type;
    int first;
    int count = 0;

    assert(name);
    assert(out || max == 0);
    type = rec_indexed(type_index);
    /* A file the answer names that moved under the index (written by another
     * program) is read again first. */
    for( int pass = 0; pass < 2; pass++ )
    {
        int stale = 0;

        first = rec_first(type, name);
        for( int e = first; first >= 0 && e < type->entry_count && strcmp(type->entries[e].name, name) == 0; e++ )
        {
            struct rec_file* file = &type->files[type->entries[e].file];
            int64_t mtime;
            int64_t size;

            if( !rec_stat(file->rel, &mtime, &size) || mtime != file->mtime || size != file->size )
            {
                file->dirty = 1;
                stale = 1;
            }
        }
        if( !stale )
            break;
        type = rec_indexed(type_index);
    }
    first = rec_first(type, name);
    for( int e = first; first >= 0 && e < type->entry_count && strcmp(type->entries[e].name, name) == 0; e++ )
    {
        const struct rec_file* file = &type->files[type->entries[e].file];

        if( count >= max )
            break;
        snprintf(out[count].rel, sizeof(out[count].rel), "%s", file->rel);
        out[count].line = type->entries[e].line;
        out[count].rank = file->rank;
        out[count].shared = rec_other_by(type, file->rel);
        count++;
    }
    return count;
}

static int
rec_where(
    const char* content_dir,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out,
    int max)
{
    if( !rec_context(content_dir) )
        return 0;
    return rec_where_current(type, name, out, max);
}

int
Editor_RecordsWhere(
    const char* content_dir,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out,
    int max)
{
    int count;

    rec_lock();
    count = rec_where(content_dir, type, name, out, max);
    rec_unlock();
    return count;
}

int
Editor_RecordsWhereIn(
    const char* content_dir,
    const char* label,
    const char* rev,
    const char* world,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out,
    int max)
{
    int count;

    assert(content_dir);
    assert(label);
    assert(rev);
    assert(name);
    rec_lock();
    rec_select(content_dir, label, rev, world ? world : "");
    count = rec_where_current(type, name, out, max);
    rec_unlock();
    return count;
}

int
Editor_RecordsBase(
    const char* content_dir,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out)
{
    struct Editor_RecordsPlace places[16];
    int count;

    assert(out);
    rec_lock();
    count = rec_where(content_dir, type, name, places, 16);
    rec_unlock();
    for( int i = 0; i < count; i++ )
        if( places[i].rank == 0 )
        {
            *out = places[i];
            return 1;
        }
    return 0;
}

int
Editor_RecordsFiles(
    const char* content_dir,
    int t,
    char*** out)
{
    struct rec_type* type;
    int count = 0;

    assert(out);
    assert(t >= 0);
    assert(t < EDITOR_RECORDS_TYPE_COUNT);
    *out = NULL;
    rec_lock();
    if( rec_context(content_dir) )
    {
        type = rec_list(t);
        count = type->file_count;
        *out = ToriMem_Alloc(ToriMem_Editor(), sizeof(**out) * (size_t)(count + 1));
        assert(*out);
        for( int i = 0; i < count; i++ )
        {
            (*out)[i] = ToriMem_Strdup(ToriMem_Editor(), type->files[i].rel);
            assert((*out)[i]);
        }
    }
    rec_unlock();
    return count;
}

int
Editor_RecordsFilesIn(
    const char* content_dir,
    const char* label,
    const char* rev,
    const char* world,
    int t,
    char*** out)
{
    struct rec_type* type;
    int count;

    assert(content_dir);
    assert(label);
    assert(rev);
    assert(out);
    assert(t >= 0);
    assert(t < EDITOR_RECORDS_TYPE_COUNT);
    rec_lock();
    rec_select(content_dir, label, rev, world ? world : "");
    type = rec_list(t);
    count = type->file_count;
    *out = ToriMem_Alloc(ToriMem_Editor(), sizeof(**out) * (size_t)(count + 1));
    assert(*out);
    for( int i = 0; i < count; i++ )
    {
        (*out)[i] = ToriMem_Strdup(ToriMem_Editor(), type->files[i].rel);
        assert((*out)[i]);
    }
    rec_unlock();
    return count;
}

void
Editor_RecordsFilesFree(
    char** files,
    int count)
{
    for( int i = 0; i < count; i++ )
        ToriMem_Free(ToriMem_Editor(), files[i]);
    ToriMem_Free(ToriMem_Editor(), files);
}

int
Editor_RecordsListed(
    const char* content_dir,
    const char* rel)
{
    int const t = Editor_RecordsTypeOfPath(rel);
    int found = 0;

    if( t < 0 )
        return 0;
    rec_lock();
    if( rec_context(content_dir) )
    {
        const struct rec_type* type = rec_list(t);
        for( int i = 0; i < type->file_count && !found; i++ )
            found = strcmp(type->files[i].rel, rel) == 0;
    }
    rec_unlock();
    return found;
}

int
Editor_RecordsShared(
    const char* content_dir,
    const char* rel)
{
    int const t = Editor_RecordsTypeOfPath(rel);
    int by = 0;

    assert(rel);
    if( t < 0 )
        return 0;
    rec_lock();
    if( rec_context(content_dir) )
        by = rec_other_by(rec_list(t), rel);
    rec_unlock();
    return by;
}

int
Editor_RecordsRank(
    const char* content_dir,
    int t,
    const char* rel)
{
    struct rec_type* type;
    int export_listed = 0;

    assert(rel);
    assert(t >= 0);
    assert(t < EDITOR_RECORDS_TYPE_COUNT);
    rec_lock();
    if( !rec_context(content_dir) )
    {
        rec_unlock();
        return 3;
    }
    type = rec_list(t);
    for( int i = 0; i < type->file_count; i++ )
    {
        if( strcmp(type->files[i].rel, rel) == 0 )
        {
            int const rank = type->files[i].rank;
            rec_unlock();
            return rank;
        }
        export_listed |= type->files[i].rank == 0 && Editor_RecordsIsExport(type->files[i].rel);
    }
    /* Not listed (a file a save is about to make): where it would rank. */
    {
        int const rank = rec_rank(type, t, rel, export_listed);
        rec_unlock();
        return rank;
    }
}

/* ---- where a record with no home goes ------------------------------------- */

static int
rec_form_word(
    const char* name,
    size_t length,
    size_t* out_cut)
{
    static const char* const k_words[] = { "f",    "m",     "male", "female", "left",  "right", "open",
                                           "closed", "lit", "unlit", "full",  "empty", "noted", "cert" };

    for( size_t w = 0; w < sizeof(k_words) / sizeof(k_words[0]); w++ )
    {
        size_t const n = strlen(k_words[w]);
        if( length > n + 1 && name[length - n - 1] == '_' && memcmp(name + length - n, k_words[w], n) == 0 )
        {
            *out_cut = length - n - 1;
            return 1;
        }
    }
    return 0;
}

static int
rec_home_for(
    const char* content_dir,
    int type,
    const char* name,
    char* out,
    size_t out_size)
{
    size_t length;
    size_t cut;
    int written;

    assert(name);
    assert(out);
    assert(out_size > 0);
    assert(type >= 0);
    assert(type < EDITOR_RECORDS_TYPE_COUNT);
    out[0] = '\0';
    if( !rec_context(content_dir) )
        return 0;
    /* A type whose list still names the revision's export: its base is that
     * file, and a new base block joins it (as before the lists). */
    {
        const struct rec_type* listed = rec_list(type);
        for( int i = 0; i < listed->file_count; i++ )
            if( listed->files[i].rank == 0 && Editor_RecordsIsExport(listed->files[i].rel) )
            {
                if( strlen(listed->files[i].rel) >= out_size )
                    return 0;
                snprintf(out, out_size, "%s", listed->files[i].rel);
                return 1;
            }
    }
    /* organize_apply.py family(): re.sub(r"(_?\d+)+$", "", name), then one
     * form word; the name itself when that leaves nothing. */
    length = strlen(name);
    while( length > 0 && name[length - 1] >= '0' && name[length - 1] <= '9' )
    {
        while( length > 0 && name[length - 1] >= '0' && name[length - 1] <= '9' )
            length--;
        if( length > 0 && name[length - 1] == '_' )
            length--;
    }
    if( rec_form_word(name, length, &cut) )
        length = cut;
    if( length == 0 )
        length = strlen(name);
    {
        char family[256];

        written = snprintf(family, sizeof(family), "%.*s", (int)length, name);
        if( written <= 0 || (size_t)written >= sizeof(family) )
            return 0;
        return Editor_WorldFile(g_rec.rev, EDITOR_WORLDFILE_HOME, family, k_types[type], out, out_size);
    }
}

int
Editor_RecordsHomeFor(
    const char* content_dir,
    int type,
    const char* name,
    char* out,
    size_t out_size)
{
    int done;

    rec_lock();
    done = rec_home_for(content_dir, type, name, out, out_size);
    rec_unlock();
    return done;
}

/* ---- staying current ------------------------------------------------------ */

void
Editor_RecordsNote(const char* rel)
{
    int t;

    assert(rel);
    rec_lock();
    for( int c = 0; c < REC_CTX_MAX; c++ )
    {
        struct rec_ctx* ctx = &g_ctxs[c];

        if( !ctx->content_dir[0] )
            continue;
        t = Editor_RecordsTypeOfList(rel);
        if( t >= 0 )
            ctx->types[t].list_mtime = -2;
        else if( (t = Editor_RecordsTypeOfPath(rel)) >= 0 )
            for( int i = 0; i < ctx->types[t].file_count; i++ )
                if( strcmp(ctx->types[t].files[i].rel, rel) == 0 )
                    ctx->types[t].files[i].dirty = 1;
    }
    rec_unlock();
}

/* ---- a snapshot for another thread ---------------------------------------- */

static int
rec_snap_cmp(
    const void* a,
    const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

void
Editor_RecordsSnapshotTake(
    const char* content_dir,
    struct Editor_RecordsSnapshot* out)
{
    int total = 0;
    char** keys;

    assert(out);
    memset(out, 0, sizeof(*out));
    rec_lock();
    if( !rec_context(content_dir) )
    {
        rec_unlock();
        return;
    }
    for( int t = 0; t < EDITOR_RECORDS_TYPE_COUNT; t++ )
        total += rec_list(t)->file_count;
    if( total == 0 )
    {
        rec_unlock();
        return;
    }
    /* "<path>\0<type><rank><shared>": sorted by path, the three bytes after
     * it (shared: rec_other_by's bits). */
    keys = ToriMem_Alloc(ToriMem_Editor(), sizeof(*keys) * (size_t)total);
    assert(keys);
    for( int t = 0; t < EDITOR_RECORDS_TYPE_COUNT; t++ )
    {
        const struct rec_type* type = &g_rec.types[t];
        for( int i = 0; i < type->file_count; i++ )
        {
            size_t const n = strlen(type->files[i].rel);
            char* key = ToriMem_Alloc(ToriMem_Editor(), n + 4);
            assert(key);
            memcpy(key, type->files[i].rel, n + 1);
            key[n + 1] = (char)t;
            key[n + 2] = (char)type->files[i].rank;
            key[n + 3] = (char)rec_other_by(type, type->files[i].rel);
            keys[out->count++] = key;
        }
    }
    rec_unlock();
    qsort(keys, (size_t)out->count, sizeof(*keys), rec_snap_cmp);
    out->paths = keys;
    out->types = ToriMem_Alloc(ToriMem_Editor(), (size_t)out->count);
    out->ranks = ToriMem_Alloc(ToriMem_Editor(), (size_t)out->count);
    out->bases = ToriMem_Alloc(ToriMem_Editor(), (size_t)out->count);
    out->shared = ToriMem_Alloc(ToriMem_Editor(), (size_t)out->count);
    assert(out->types);
    assert(out->ranks);
    assert(out->bases);
    assert(out->shared);
    for( int i = 0; i < out->count; i++ )
    {
        size_t const n = strlen(keys[i]);
        out->types[i] = (unsigned char)keys[i][n + 1];
        out->ranks[i] = (unsigned char)keys[i][n + 2];
        out->bases[i] = (unsigned char)Editor_RecordsIsBase(keys[i], out->ranks[i]);
        out->shared[i] = (unsigned char)keys[i][n + 3];
    }
}

int
Editor_RecordsSnapshotFind(
    const struct Editor_RecordsSnapshot* snapshot,
    const char* rel)
{
    char* const* found;

    assert(snapshot);
    assert(rel);
    if( snapshot->count == 0 )
        return -1;
    found = bsearch(&rel, snapshot->paths, (size_t)snapshot->count, sizeof(*snapshot->paths), rec_snap_cmp);
    return found ? (int)(found - snapshot->paths) : -1;
}

void
Editor_RecordsSnapshotFree(struct Editor_RecordsSnapshot* snapshot)
{
    if( !snapshot )
        return;
    for( int i = 0; i < snapshot->count; i++ )
        ToriMem_Free(ToriMem_Editor(), snapshot->paths[i]);
    ToriMem_Free(ToriMem_Editor(), snapshot->paths);
    ToriMem_Free(ToriMem_Editor(), snapshot->types);
    ToriMem_Free(ToriMem_Editor(), snapshot->ranks);
    ToriMem_Free(ToriMem_Editor(), snapshot->bases);
    ToriMem_Free(ToriMem_Editor(), snapshot->shared);
    memset(snapshot, 0, sizeof(*snapshot));
}
