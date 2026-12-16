/**
 * The desktop EditorHost: the content tree, reached directly.
 *
 * No daemon and no socket — on this binding the seam collapses to a function
 * call, which is the whole point of putting it behind a vtable rather than
 * behind a process boundary that the desktop case would then have to pay for.
 */

#include "telemetry/telemetry.h"
#include "editor_host.h"
#include "editor_alloc.h"
#include "editor_cfg.h"
#include "editor_doc.h"
#include "editor_if.h"
#include "editor_open_cmd.h"
#include "editor_records.h"
#include "editor_spawn.h"
#include "editor_worldfile.h"
#include "mem/torirs_mem.h"
#include "rscache_nameids.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "log/torirs_log.h"

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <signal.h>
#endif
#if defined(__APPLE__)
#include <crt_externs.h>
#include <libproc.h>
#endif

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define editor_mkdir(path) _mkdir(path)
#else
#define editor_mkdir(path) mkdir(path, 0755)
#endif

/* Replace `path` with `temp` in one step. POSIX rename does; Win32's rename
 * refuses an existing target, so MoveFileEx with REPLACE_EXISTING (as
 * platform_x_io.c and torirs_server_savefile.c do it). 0 on success. */
static int
editor_replace_file(
    const char* temp,
    const char* path)
{
#ifdef _WIN32
    if( MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) )
        return 0;
    errno = EACCES;
    return -1;
#else
    return rename(temp, path);
#endif
}

/* The scripted spawns' walk (every .spawn under server/scripts that is not
 * the generated areas/world one or the edited one) runs on a worker thread
 * where the platform has one, as the catalog's warm build does; the web and
 * win32 lanes walk inline. The walk allocates through
 * ToriMem_Editor(), a HEAP group, which the catalog's thread does too. */
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
#include <pthread.h>
#define LOCAL_SPAWNS_THREAD 1
#else
#define LOCAL_SPAWNS_THREAD 0
#endif

/** A snapshot older than this starts a new walk on the next ask (answered
 *  from the snapshot as it stands; the walk lands for the ask after). */
#define LOCAL_SPAWNS_REFRESH_S 30

/**
 * The scripted spawns, every row of every quest's and skill's .spawn file,
 * as one snapshot the "spawns:m<x>_<z>" documents are cut from. The walk is
 * a stat of every entry under server/scripts (58k on an OSRS tree, 2-3 s on
 * a cold disk), and until 2026-11-08 every square open ran it on
 * the UI thread; now the first open joins the walk the host's open started,
 * and every later one answers from the snapshot.
 */
struct scripted_spawns
{
    /** The snapshot answered from; `built` once a walk has landed. */
    struct Editor_SpawnFile rows;
    int built;
    time_t walked_at;
    /** A walk in flight fills `fresh`; the landing swaps it into `rows`. */
    struct Editor_SpawnFile fresh;
    int walking;
#if LOCAL_SPAWNS_THREAD
    pthread_t thread;
    int thread_live;
#endif
    int done;
};

struct local_host
{
    char content_dir[1024];
    /** As opened; nothing reads it since File > Bake went (2026-12-13). */
    char repo_root[1024];
    /** Path of the lockfile while this session holds it; empty when it does not. */
    char lock_path[1100];
    /** Who holds the tree when the last acquire found it taken
     *  ("<content_dir> is held by pid N (...)"); empty otherwise. */
    char lock_holder[1024];
    /** Editor_HostLocalSetLockPath: the session's own lockfile and what the
     *  holder sentence calls it; "" is the tree-wide .editor-session.lock. */
    char lock_file[1100];
    char lock_label[256];
    struct scripted_spawns spawns;
    /** Editor_HostLocalVersionOf: files a save has yet to make, each the
     *  open world's version of another file (Make copy's plan says so). */
    struct
    {
        char rel[EDITOR_RECORDS_PATH_MAX];
        char of[EDITOR_RECORDS_PATH_MAX];
    } versions[8];
    int version_count;
};

static void
scripted_spawns_land(
    struct local_host* host,
    int wait);

static void
square_path(
    const struct local_host* host,
    char* out,
    size_t out_size,
    int map_x,
    int map_z,
    const char* extension)
{
    assert(host);
    assert(out);
    assert(extension);

    /* The tree's own squares: maps/<rev> in the first-seen layout. */
    snprintf(out, out_size, "%s/%s/m%d_%d.%s", host->content_dir, Editor_DocTreeAssetDir(host->content_dir, "maps"),
             map_x, map_z, extension);
}

/*
 * Line endings. Every file this host reads and writes is a text document, and
 * a content tree may be CRLF: Git for Windows checks text out that way by
 * default (core.autocrlf), and a tree copied from such a checkout keeps it.
 * The parsers and the documents work in "\n" only, so a CRLF file is read as
 * LF, and a save writes "\r\n" again when the file it replaces is CRLF. An
 * untouched document then writes back byte for byte, and a one-tile edit is a
 * one-line change on every checkout, not a rewrite of every line.
 */

/** Every "\r\n" in `blob` becomes "\n", in place (a lone '\r' is data). */
static void
text_crlf_to_lf(struct EditorHost_Blob* blob)
{
    size_t out = 0;

    assert(blob);
    for( size_t at = 0; at < blob->size; at++ )
    {
        if( blob->data[at] == '\r' && at + 1 < blob->size && blob->data[at + 1] == '\n' )
            continue;
        blob->data[out++] = blob->data[at];
    }
    blob->data[out] = '\0';
    blob->size = out;
}

static enum EditorHost_Status
read_whole_file(
    const char* path,
    struct EditorHost_Blob* out_blob)
{
    FILE* file;
    long size;
    char* data;

    assert(path);
    assert(out_blob);

    out_blob->data = NULL;
    out_blob->size = 0;

    file = fopen(path, "rb");
    if( !file )
        return EDITOR_HOST_ABSENT;

    if( fseek(file, 0, SEEK_END) != 0 )
    {
        fclose(file);
        return EDITOR_HOST_IO_ERROR;
    }
    size = ftell(file);
    if( size < 0 )
    {
        fclose(file);
        return EDITOR_HOST_IO_ERROR;
    }
    rewind(file);

    data = ToriMem_Alloc(ToriMem_Editor(), (size_t)size + 1);

    if( size > 0 && fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        ToriMem_Free(ToriMem_Editor(), data);
        fclose(file);
        return EDITOR_HOST_IO_ERROR;
    }
    fclose(file);

    data[size] = '\0';
    out_blob->data = data;
    out_blob->size = (size_t)size;
    text_crlf_to_lf(out_blob);
    return EDITOR_HOST_OK;
}

/** 1 when `path` exists and its first line ends "\r\n": the file is a CRLF
 *  file and its rewrite keeps that. */
static int
file_is_crlf(const char* path)
{
    FILE* file = fopen(path, "rb");
    char head[4096];
    size_t got;
    char const* newline;

    if( !file )
        return 0;
    got = fread(head, 1, sizeof(head), file);
    fclose(file);
    newline = memchr(head, '\n', got);
    return newline && newline > head && newline[-1] == '\r';
}

/* The files the last document save wrote or removed, from the content root
 * (Editor_HostLocalSavedCount): a record save can write two (a record
 * organized out of the dump: its home and the dump) and a list besides, and
 * the editor server's change journal must hear of each. */
#define HOST_SAVED_MAX 8
static char g_host_saved[HOST_SAVED_MAX][1024];
static int g_host_saved_count;

/* `path` (absolute) was written or removed: the journal above, and the
 * record lookup (editor_records.h) reads its headers again. */
static void
host_wrote(
    const struct local_host* host,
    const char* path)
{
    size_t const n = strlen(host->content_dir);
    const char* rel;

    if( strncmp(path, host->content_dir, n) != 0 || path[n] != '/' )
        return;
    rel = path + n + 1;
    Editor_RecordsNote(rel);
    for( int i = 0; i < g_host_saved_count; i++ )
        if( strcmp(g_host_saved[i], rel) == 0 )
            return;
    if( g_host_saved_count < HOST_SAVED_MAX )
        snprintf(g_host_saved[g_host_saved_count++], sizeof(g_host_saved[0]), "%s", rel);
}

int
Editor_HostLocalSavedCount(void)
{
    return g_host_saved_count;
}

const char*
Editor_HostLocalSaved(int i)
{
    assert(i >= 0);
    assert(i < g_host_saved_count);
    return g_host_saved[i];
}

/** Remove the file at `path`: absent is the state asked for, and a path that
 *  is not there is that already. */
static enum EditorHost_Status
host_remove(
    const struct local_host* host,
    const char* path)
{
    if( access(path, F_OK) != 0 && errno == ENOENT )
        return EDITOR_HOST_OK;
    remove(path);
    host_wrote(host, path);
    return EDITOR_HOST_OK;
}

/**
 * Write via a temporary beside the target, then rename.
 *
 * The rename is what makes this atomic: a reader sees either the old file or
 * the new one. Writing in place would leave a truncated square on disk if the
 * process died mid-write, and a truncated `.jm2` is not a recoverable state —
 * the tiles it lost are simply gone.
 *
 * The temporary sits in the same directory so the rename stays within one
 * filesystem, where it is atomic.
 */
static enum EditorHost_Status
write_file_atomic(
    const struct local_host* host,
    const char* path,
    const char* text,
    size_t length)
{
    char temp_path[1200];
    FILE* file;
    int written_ok = 1;

    assert(host);
    (void)host;
    assert(path);
    assert(text || length == 0);

    snprintf(temp_path, sizeof(temp_path), "%s.tmp", path);

    /* Read before the temporary exists: the target's own line ending. */
    int const crlf = file_is_crlf(path);
    /* A NEW file at the temporary's name, never whatever is there (a stray
     * temporary can be a link to another file, and opening it to write would
     * write that file). Its own name goes first, then the file is created
     * exclusively. */
    if( remove(temp_path) != 0 && errno != ENOENT )
    {
        TORIRS_ERR("editor: cannot clear %s: %s\n", temp_path, strerror(errno));
        return EDITOR_HOST_IO_ERROR;
    }
    {
#ifdef O_BINARY
        int const fd = open(temp_path, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0644);
#else
        int const fd = open(temp_path, O_WRONLY | O_CREAT | O_EXCL, 0644);
#endif
        if( fd < 0 )
        {
            TORIRS_ERR("editor: cannot open %s: %s\n", temp_path, strerror(errno));
            return EDITOR_HOST_IO_ERROR;
        }
        file = fdopen(fd, "wb");
        assert(file);
    }
    if( crlf )
    {
        /* Each "\n" goes out as "\r\n" (one already preceded by '\r' as is). */
        size_t run = 0;
        for( size_t at = 0; at < length && written_ok; at++ )
        {
            if( text[at] != '\n' || (at > 0 && text[at - 1] == '\r') )
                continue;
            written_ok = fwrite(text + run, 1, at - run, file) == at - run && fwrite("\r\n", 1, 2, file) == 2;
            run = at + 1;
        }
        if( written_ok && run < length )
            written_ok = fwrite(text + run, 1, length - run, file) == length - run;
    }
    else if( length > 0 )
        written_ok = fwrite(text, 1, length, file) == length;
    if( !written_ok )
    {
        TORIRS_LOG("editor: short write to %s\n", temp_path);
        fclose(file);
        remove(temp_path);
        return EDITOR_HOST_IO_ERROR;
    }
    if( fclose(file) != 0 )
    {
        TORIRS_ERR("editor: cannot close %s: %s\n", temp_path, strerror(errno));
        remove(temp_path);
        return EDITOR_HOST_IO_ERROR;
    }
    if( editor_replace_file(temp_path, path) != 0 )
    {
        TORIRS_ERR("editor: cannot rename onto %s: %s\n", path, strerror(errno));
        remove(temp_path);
        return EDITOR_HOST_IO_ERROR;
    }
    host_wrote(host, path);
    return EDITOR_HOST_OK;
}

/* ---- a file the editor makes joins the open revconfig's list --------------- */

/* A record file of every config type (cachepack's cp_types.c), wherever it
 * lives: the type's own list. */
static const char* const k_list_types[][2] = {
    { ".underlay", "underlay.packsources" }, { ".overlay", "overlay.packsources" },
    { ".idk", "idk.packsources" },           { ".inv", "inv.packsources" },
    { ".loc", "loc.packsources" },           { ".enum", "enum.packsources" },
    { ".npc", "npc.packsources" },           { ".obj", "obj.packsources" },
    { ".param", "param.packsources" },       { ".seq", "seq.packsources" },
    { ".spotanim", "spotanim.packsources" }, { ".varbit", "varbit.packsources" },
    { ".varp", "varp.packsources" },         { ".varc", "varc.packsources" },
    { ".hitsplat", "hitsplat.packsources" }, { ".healthbar", "healthbar.packsources" },
    { ".struct", "struct.packsources" },     { ".mapelement", "mapelement.packsources" },
    { ".dbrow", "dbrow.packsources" },       { ".dbtable", "dbtable.packsources" },
};

const char*
Editor_HostListFor(const char* rel)
{
    size_t length;

    assert(rel);
    length = strlen(rel);
    for( size_t t = 0; t < sizeof(k_list_types) / sizeof(k_list_types[0]); t++ )
    {
        size_t n = strlen(k_list_types[t][0]);

        if( length > n && strcmp(rel + length - n, k_list_types[t][0]) == 0 )
            return k_list_types[t][1];
    }
    if( (length > 4 && strcmp(rel + length - 4, ".rs2") == 0) ||
        (length > 9 && strcmp(rel + length - 9, ".constant") == 0) )
        return "script.packsources";
    if( length > 6 && strcmp(rel + length - 6, ".spawn") == 0 )
        return "spawn.packsources";
    return NULL;
}

/* One line of a list: [start, end) without its newline, and whether it names
 * a path (not blank, not a comment). */
static int
list_line(
    const char* text,
    size_t length,
    size_t at,
    size_t* end,
    size_t* next)
{
    size_t e = at;

    while( e < length && text[e] != '\n' )
        e++;
    *next = e < length ? e + 1 : e;
    while( e > at && (text[e - 1] == '\r' || text[e - 1] == ' ' || text[e - 1] == '\t') )
        e--;
    *end = e;
    if( e == at )
        return 0;
    if( text[at] == ';' || text[at] == '#' || (text[at] == '/' && at + 1 < e && text[at + 1] == '/') )
        return 0;
    return 1;
}

/* Whether [at, end) is a version note (editor_worldfile.h): it belongs to the
 * path line under it. */
static int
list_is_note(
    const char* text,
    size_t at,
    size_t end)
{
    static const char k_note[] = EDITOR_WORLDFILE_NOTE;

    return end - at >= sizeof(k_note) - 1 && memcmp(text + at, k_note, sizeof(k_note) - 1) == 0;
}

static int
list_cmp(
    const char* text,
    size_t at,
    size_t end,
    const char* path)
{
    size_t const n = strlen(path);
    size_t const m = end - at;
    int c = memcmp(text + at, path, m < n ? m : n);

    if( c != 0 )
        return c;
    return m < n ? -1 : (m > n ? 1 : 0);
}

int
Editor_HostListTextEdit(
    const char* text,
    size_t length,
    const char* add,
    const char* add_note,
    const char* remove,
    int ordered,
    char** out,
    size_t* out_length)
{
    size_t const add_length = add ? strlen(add) : 0;
    size_t const note_length = add_note ? strlen(add_note) : 0;
    size_t cut_start = 0;
    size_t cut_end = 0;
    size_t insert_at = length;
    int have_add = 0;
    int insert_found = 0;
    int remove_found = 0;
    size_t after_last = length;
    size_t note_run = (size_t)-1;
    char* merged;
    size_t w = 0;

    assert(text || length == 0);
    assert(out);
    assert(out_length);
    *out = NULL;
    *out_length = 0;
    for( size_t at = 0; at < length; )
    {
        size_t end;
        size_t next;
        int const is_path = list_line(text, length, at, &end, &next);

        if( !is_path )
        {
            /* A note belongs to the path line under it: a line put before
             * that path goes above its note, and the note goes with it. */
            if( list_is_note(text, at, end) )
            {
                if( note_run == (size_t)-1 )
                    note_run = at;
            }
            else
                note_run = (size_t)-1;
            at = next;
            continue;
        }
        if( remove && list_cmp(text, at, end, remove) == 0 )
        {
            cut_start = note_run != (size_t)-1 ? note_run : at;
            cut_end = next;
            remove_found = 1;
        }
        after_last = next;
        if( add && list_cmp(text, at, end, add) == 0 )
            have_add = 1;
        if( add && !ordered && !insert_found && list_cmp(text, at, end, add) > 0 )
        {
            insert_at = note_run != (size_t)-1 ? note_run : at;
            insert_found = 1;
        }
        note_run = (size_t)-1;
        at = next;
    }
    if( have_add )
        add = NULL;
    if( !add && cut_end == cut_start )
        return 0;
    if( ordered )
        /* The load order: in the removed line's place, else after the last. */
        insert_at = remove_found ? cut_start : after_last;

    merged = ToriMem_Alloc(ToriMem_Editor(), length + add_length + note_length + 4);
    for( size_t at = 0; at <= length; at++ )
    {
        if( add && at == insert_at )
        {
            /* The list's last line may have no newline: the new line starts
             * one. */
            if( at == length && length > 0 && text[length - 1] != '\n' )
                merged[w++] = '\n';
            if( add_note )
            {
                memcpy(merged + w, add_note, note_length);
                w += note_length;
                merged[w++] = '\n';
            }
            memcpy(merged + w, add, add_length);
            w += add_length;
            merged[w++] = '\n';
        }
        if( at == length )
            break;
        if( at >= cut_start && at < cut_end )
            continue;
        merged[w++] = text[at];
    }
    *out = merged;
    *out_length = w;
    return 1;
}

/* ---- the lists against the world's own folders ----------------------------- */

struct lists_check
{
    const char* content_dir;
    const char* world;
    Editor_HostListProblem problem;
    void* context;
    /* "<list>\n<path>" for every line of every list and every
     * `// unlisted: <path>` note (as "<list>\n<path>" too), sorted. */
    char** named;
    int named_count;
    int named_capacity;
    int errors;
};

static void
lists_check_name(
    struct lists_check* check,
    const char* list,
    const char* path,
    size_t length)
{
    size_t const list_length = strlen(list);
    char* entry;

    if( check->named_count == check->named_capacity )
    {
        check->named_capacity = check->named_capacity ? check->named_capacity * 2 : 256;
        check->named = ToriMem_Realloc(ToriMem_Editor(), check->named, sizeof(*check->named) * (size_t)check->named_capacity);
        assert(check->named);
    }
    entry = ToriMem_Alloc(ToriMem_Editor(), list_length + length + 2);
    assert(entry);
    memcpy(entry, list, list_length);
    entry[list_length] = '\n';
    memcpy(entry + list_length + 1, path, length);
    entry[list_length + 1 + length] = '\0';
    check->named[check->named_count++] = entry;
}

static int
lists_check_cmp(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

/* Whether `rel` is under a world's old `replaces/` folder (the first folder of
 * its tree), or with `exact` is that folder ("<root><world>/replaces/"):
 * there is none, and a list line or the folder is an error. */
static int
lists_old_version_folder(
    const char* rel,
    int exact)
{
    size_t root = 0;
    const char* rest = editor_worldfile_rest(rel, &root);

    return rest && strncmp(rest, "replaces/", 9) == 0 && (!exact || rest[9] == '\0');
}

/* One list: each path line's file must be there; its lines and its
 * `// unlisted:` notes are remembered for the folder walk. */
static void
lists_check_list(
    struct lists_check* check,
    const char* list)
{
    static const char k_unlisted[] = "// unlisted: ";
    char rel[300];
    char path[1500];
    struct EditorHost_Blob blob;
    int line = 0;

    snprintf(rel, sizeof(rel), "pack/%s/%s", check->world, list);
    snprintf(path, sizeof(path), "%s/%s", check->content_dir, rel);
    if( read_whole_file(path, &blob) != EDITOR_HOST_OK )
    {
        check->errors++;
        check->problem(check->context, 1, rel, 0, rel, "missing: every world has all its lists, and a build stops without it");
        return;
    }
    for( size_t at = 0; at < blob.size; )
    {
        size_t end;
        size_t next;
        int const is_path = list_line(blob.data, blob.size, at, &end, &next);

        line++;
        if( !is_path )
        {
            if( end - at > sizeof(k_unlisted) - 1 && memcmp(blob.data + at, k_unlisted, sizeof(k_unlisted) - 1) == 0 )
            {
                size_t const from = at + sizeof(k_unlisted) - 1;
                size_t to = from;

                while( to < end && blob.data[to] != ' ' && blob.data[to] != '\t' )
                    to++;
                lists_check_name(check, list, blob.data + from, to - from);
            }
            at = next;
            continue;
        }
        {
            char file[1500];
            char subject[1100];
            char message[1700];
            struct stat info;

            snprintf(file, sizeof(file), "%s/%.*s", check->content_dir, (int)(end - at), blob.data + at);
            snprintf(subject, sizeof(subject), "%.*s", (int)(end - at), blob.data + at);
            if( lists_old_version_folder(subject, 0) )
            {
                check->errors++;
                snprintf(message, sizeof(message),
                    "%s is under a replaces/ folder: there is none any more. A world's file is at its own path and "
                    "its list names it there (`// version of <file>` above the line when it was made from "
                    "another's)",
                    subject);
                check->problem(check->context, 1, rel, line, subject, message);
            }
            if( stat(file, &info) != 0 || !S_ISREG(info.st_mode) )
            {
                check->errors++;
                snprintf(message, sizeof(message), "%.*s does not exist: the next build stops on this line", (int)(end - at),
                    blob.data + at);
                snprintf(subject, sizeof(subject), "%.*s", (int)(end - at), blob.data + at);
                check->problem(check->context, 1, rel, line, subject, message);
            }
        }
        lists_check_name(check, list, blob.data + at, end - at);
        at = next;
    }
    Editor_HostBlobFree(&blob);
}

/* The files under `rel` (a folder from the content root) that a list takes
 * and no list line or note names. */
static void
lists_check_walk(
    struct lists_check* check,
    const char* rel)
{
    char dir_path[1500];
    DIR* dir;
    struct dirent* entry;

    snprintf(dir_path, sizeof(dir_path), "%s/%s", check->content_dir, rel);
    dir = opendir(dir_path);
    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        char child[1100];
        char full[1700];
        struct stat info;
        const char* list;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(child, sizeof(child), "%s/%s", rel, entry->d_name);
        snprintf(full, sizeof(full), "%s/%s", check->content_dir, child);
        if( stat(full, &info) != 0 )
            continue;
        if( S_ISDIR(info.st_mode) )
        {
            char probe[1200];

            snprintf(probe, sizeof(probe), "%s/", child);
            if( lists_old_version_folder(probe, 1) )
            {
                check->errors++;
                check->problem(check->context, 1, child, 0, child,
                    "a replaces/ folder: there is none any more; a world's files are at their own paths, each "
                    "named by its list");
            }
            lists_check_walk(check, child);
            continue;
        }
        list = Editor_HostListFor(child);
        if( !list || !S_ISREG(info.st_mode) )
            continue;
        {
            char key[1200];
            const char* probe = key;
            char message[1500];

            snprintf(key, sizeof(key), "%s\n%s", list, child);
            if( check->named_count > 0
                && bsearch(&probe, check->named, (size_t)check->named_count, sizeof(*check->named), lists_check_cmp) )
                continue;
            snprintf(message, sizeof(message),
                "in no revconfig: pack/%s/%s does not name it, so no build reads it (a save in the editor adds the "
                "line; or say `// unlisted: %s <why>` there)",
                check->world, list, child);
            check->problem(check->context, 0, child, 1, child, message);
        }
    }
    closedir(dir);
}

int
Editor_HostListsCheck(
    const char* content_dir,
    const char* world,
    Editor_HostListProblem problem,
    void* context)
{
    struct lists_check check;
    char rel[300];

    assert(content_dir);
    assert(world);
    assert(world[0]);
    assert(problem);
    memset(&check, 0, sizeof(check));
    check.content_dir = content_dir;
    check.world = world;
    check.problem = problem;
    check.context = context;
    lists_check_list(&check, "script.packsources");
    lists_check_list(&check, "spawn.packsources");
    for( size_t t = 0; t < sizeof(k_list_types) / sizeof(k_list_types[0]); t++ )
        lists_check_list(&check, k_list_types[t][1]);
    if( check.named_count > 0 )
        qsort(check.named, (size_t)check.named_count, sizeof(*check.named), lists_check_cmp);
    /* The world's own folders: what only its lists build (a revision's
     * included, when the open revconfig is the revision). */
    for( int i = 0; Editor_WorldFileRoot(world, i, rel, sizeof(rel)); i++ )
        lists_check_walk(&check, rel);
    for( int i = 0; i < check.named_count; i++ )
        ToriMem_Free(ToriMem_Editor(), check.named[i]);
    ToriMem_Free(ToriMem_Editor(), check.named);
    return check.errors;
}

/* FNV-1a of a file, the hash a version note records (torirs_maped_links.c
 * ToriRSMapEd_LinksFileHash: the links compare it to tell an official file
 * changed since the world's version of it was made). 0 when the file does not read. */
static int
list_file_hash(
    const char* path,
    char out[17])
{
    struct EditorHost_Blob blob;
    uint64_t hash = 1469598103934665603ull;

    out[0] = '\0';
    if( read_whole_file(path, &blob) != EDITOR_HOST_OK )
        return 0;
    for( size_t i = 0; i < blob.size; i++ )
    {
        hash ^= (unsigned char)blob.data[i];
        hash *= 1099511628211ull;
    }
    Editor_HostBlobFree(&blob);
    snprintf(out, 17, "%016llx", (unsigned long long)hash);
    return 1;
}

/* The file a list's version note above `rel`'s line names (the line's file
 * is the world's version of it: editor_worldfile.h), to `of`. 0 when `rel`
 * has no note directly above it. */
static int
list_version_of(
    const char* text,
    size_t length,
    const char* rel,
    char* of,
    size_t of_size)
{
    size_t note_at = (size_t)-1;
    size_t note_end = 0;

    of[0] = '\0';
    for( size_t at = 0; at < length; )
    {
        size_t end;
        size_t next;
        int const is_path = list_line(text, length, at, &end, &next);

        if( is_path && list_cmp(text, at, end, rel) == 0 )
        {
            char hash[40];

            return note_at != (size_t)-1
                   && Editor_WorldFileNoteParse(text + note_at, note_end - note_at, of, of_size, hash, sizeof(hash));
        }
        if( is_path || !list_is_note(text, at, end) )
            note_at = (size_t)-1;
        else
        {
            note_at = at;
            note_end = end;
        }
        at = next;
    }
    return 0;
}

/*
 * A file the editor made (`created`) or removed joins or leaves the open
 * revconfig's list (the owner's ruling, "Revconfigs spell out EVERY FILE
 * ALWAYS": a file is in no revconfig until a list names it, and the editor
 * writes the line when it makes the file). The line goes in its sorted place,
 * in the same save as the file. Only the open revconfig's list changes: an
 * edit reaches no other revconfig.
 *
 * A made file that is the world's version of another (`of`, said by the
 * caller -- a world's first save of a record another file states -- or by
 * Make copy's plan, Editor_HostLocalVersionOf; never worked out from a path)
 * takes `of`'s line, with the version note `// version of <of> hash <h>`
 * above it (editor_worldfile.h); its removal gives the note's file its line
 * back.
 */
static void
list_note_file(
    struct local_host* host,
    const char* rel,
    int created,
    const char* of)
{
    const char* list = Editor_HostListFor(rel);
    const char* world = Editor_AllocPackRevconfig();
    char tree_rev[128] = "";
    char list_rel[400];
    char list_path[1500];
    char version_of[EDITOR_RECORDS_PATH_MAX] = "";
    char note[EDITOR_RECORDS_PATH_MAX + 64] = "";
    struct EditorHost_Blob blob;
    const char* add;
    const char* drop;
    char* edited;
    size_t edited_length;

    if( !list )
        return;
    if( of )
        snprintf(version_of, sizeof(version_of), "%s", of);
    /* What Make copy's plan said of this file is used once: by the save
     * that makes it. */
    for( int i = 0; i < host->version_count; i++ )
        if( strcmp(host->versions[i].rel, rel) == 0 )
        {
            if( created && !version_of[0] )
                snprintf(version_of, sizeof(version_of), "%s", host->versions[i].of);
            host->versions[i] = host->versions[--host->version_count];
            break;
        }
    /* The open revconfig's list; with none open, the tree revision's own,
     * the lists the record lookup reads then (editor_records.h). */
    if( world && world[0] )
        world = Editor_AllocPackRevconfigLabel();
    else if( RSCache_TreeRev(host->content_dir, tree_rev, sizeof(tree_rev)) )
        world = tree_rev;
    else
        return;
    snprintf(list_rel, sizeof(list_rel), "pack/%s/%s", world, list);
    snprintf(list_path, sizeof(list_path), "%s/%s", host->content_dir, list_rel);
    if( read_whole_file(list_path, &blob) != EDITOR_HOST_OK )
    {
        /* A tree with no revconfig open and no lists of its own (a test's
         * fixture) has nothing to keep. */
        if( !tree_rev[0] )
            TORIRS_ERR("editor: %s is in no revconfig: %s does not read\n", rel, list_rel);
        return;
    }
    if( created )
    {
        add = rel;
        drop = version_of[0] ? version_of : NULL;
        if( drop )
        {
            char of_path[1600];
            char hash[17];

            snprintf(of_path, sizeof(of_path), "%s/%s", host->content_dir, version_of);
            (void)Editor_WorldFileNote(version_of, list_file_hash(of_path, hash) ? hash : NULL, note, sizeof(note));
        }
    }
    else
    {
        char of_path[1600];

        add = NULL;
        drop = rel;
        if( list_version_of(blob.data, blob.size, rel, version_of, sizeof(version_of)) )
        {
            snprintf(of_path, sizeof(of_path), "%s/%s", host->content_dir, version_of);
            if( access(of_path, F_OK) == 0 )
                add = version_of;
        }
    }
    /* spawn.packsources keeps its load order: a new spawn file goes at the end,
     * a world's version takes its original's place (Editor_HostListTextEdit). */
    if( Editor_HostListTextEdit(blob.data, blob.size, add, note[0] ? note : NULL, drop,
            strcmp(list, "spawn.packsources") == 0, &edited, &edited_length) )
    {
        if( write_file_atomic(host, list_path, edited, edited_length) == EDITOR_HOST_OK )
            TORIRS_LOG("editor: %s %s %s%s%s\n", list_rel, created ? "names" : "no longer names", rel,
                created && version_of[0] ? ", made from " : "", created && version_of[0] ? version_of : "");
        ToriMem_Free(ToriMem_Editor(), edited);
    }
    Editor_HostBlobFree(&blob);
}

/* `rel` leaves the open revconfig's list, its note with it, and no other
 * line comes back: its blocks went into another listed file. */
static void
list_drop_line(
    struct local_host* host,
    const char* rel)
{
    const char* list = Editor_HostListFor(rel);
    const char* world = Editor_AllocPackRevconfig();
    char list_path[1500];
    struct EditorHost_Blob blob;
    char* edited;
    size_t edited_length;

    if( !list || !world || !world[0] )
        return;
    snprintf(list_path, sizeof(list_path), "%s/pack/%s/%s", host->content_dir, Editor_AllocPackRevconfigLabel(), list);
    if( read_whole_file(list_path, &blob) != EDITOR_HOST_OK )
        return;
    if( Editor_HostListTextEdit(blob.data, blob.size, NULL, NULL, rel, strcmp(list, "spawn.packsources") == 0, &edited,
            &edited_length) )
    {
        if( write_file_atomic(host, list_path, edited, edited_length) == EDITOR_HOST_OK )
            TORIRS_LOG("editor: pack/%s/%s no longer names %s\n", Editor_AllocPackRevconfigLabel(), list, rel);
        ToriMem_Free(ToriMem_Editor(), edited);
    }
    Editor_HostBlobFree(&blob);
}

static enum EditorHost_Status
local_square_list(
    void* user_data,
    int* out_coords,
    int max,
    int* out_count)
{
    struct local_host* host = user_data;
    char maps_dir[1100];
    DIR* dir;
    struct dirent* entry;
    int found = 0;

    assert(host);
    assert(out_count);
    assert(out_coords || max == 0);

    snprintf(maps_dir, sizeof(maps_dir), "%s/%s", host->content_dir, Editor_DocTreeAssetDir(host->content_dir, "maps"));
    dir = opendir(maps_dir);
    if( !dir )
        return EDITOR_HOST_IO_ERROR;

    while( (entry = readdir(dir)) != NULL )
    {
        int map_x;
        int map_z;
        size_t name_length = strlen(entry->d_name);

        if( name_length < 5 || strcmp(entry->d_name + name_length - 4, ".jm2") != 0 )
            continue;
        if( sscanf(entry->d_name, "m%d_%d.jm2", &map_x, &map_z) != 2 )
            continue;

        if( found < max )
        {
            out_coords[found * 2] = map_x;
            out_coords[found * 2 + 1] = map_z;
        }
        found++;
    }
    closedir(dir);

    *out_count = found;
    return EDITOR_HOST_OK;
}

/* ---- .jl2 loc names ----------------------------------------------------------- */

/*
 * A `.jl2` names a loc the tree allocated by its name, never its id
 * (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"): `0 2 12:
 * rs2012_loc_32018 4 3`. The editor's square document holds ids, so the text
 * is translated here, at the file: a load turns each name into the id its
 * table binds, and a save turns each id the tree allocated back into its
 * name. Jagex's locs keep their ids on disk; they are facts of the cache.
 *
 * The tables: the main tree's `pack/<rev>/loc.pack` and, for a world's own
 * square (`maps/<world>/`), the world's `pack/<world>/loc.pack`, with
 * the ids the build gives their names
 * (rscache_nameids.h: a pinned line's id, else the server-only id the rule
 * numbers it).
 */

struct jl2_names
{
    int count;
    int capacity;
    int* ids;
    char** names;
};

static void
jl2_names_free(struct jl2_names* names)
{
    for( int i = 0; i < names->count; i++ )
        ToriMem_Free(ToriMem_Editor(), names->names[i]);
    ToriMem_Free(ToriMem_Editor(), names->names);
    ToriMem_Free(ToriMem_Editor(), names->ids);
    memset(names, 0, sizeof(*names));
}

static void
jl2_names_add(
    struct jl2_names* names,
    const char* name,
    int id)
{
    if( names->count == names->capacity )
    {
        names->capacity = names->capacity ? names->capacity * 2 : 256;
        names->ids = ToriMem_Realloc(ToriMem_Editor(), names->ids, sizeof(*names->ids) * (size_t)names->capacity);
        assert(names->ids);
        names->names =
            ToriMem_Realloc(ToriMem_Editor(), names->names, sizeof(*names->names) * (size_t)names->capacity);
        assert(names->names);
    }
    names->names[names->count] = ToriMem_Strdup(ToriMem_Editor(), name);
    assert(names->names[names->count]);
    names->ids[names->count] = id;
    names->count++;
}

/** The locs a square at `relative` (content-relative) writes by name, with
 *  their ids: a world's own square (maps/<world>/) names the world's own locs,
 *  the pins of its table (pack/<world>/loc.pack) the tree revision's table
 *  does not hold; every other square names none (the cache's locs are ids).
 *  `world` is the active world's folder (Editor_AllocActiveWorld's rule),
 *  frozen or not: reading its squares is not saving them. */
static void
jl2_names_load(
    const struct local_host* host,
    const char* relative,
    struct jl2_names* out)
{
    struct RSCache_NameIds ids;
    struct RSCache_NameIds tree;
    char err[512];
    char world[64];
    char label[64];
    char table[1200];

    memset(out, 0, sizeof(*out));
    err[0] = '\0';
    /* A world's own square (maps/<world>/) names the world's own locs: the
     * pins of its table (pack/<world>/loc.pack) the revision's table does not
     * state. Jagex's locs stay numbers; a labelled revision's squares name
     * nothing. */
    if( Editor_AllocWorld(host->content_dir, world, sizeof(world), label, sizeof(label)) == EDITOR_ALLOC_WORLD_FROZEN )
        return;
    if( !world[0] || strncmp(relative, "maps/", 5) != 0 || strncmp(relative + 5, world, strlen(world)) != 0
        || relative[5 + strlen(world)] != '/' )
        return;
    snprintf(table, sizeof(table), "%s/pack/%s/loc.pack", host->content_dir, world);
    if( !RSCache_NameIdsLoadTable(table, "loc", &ids, err, (int)sizeof(err)) )
    {
        /* No names: a square naming one of ours fails its load at the line
         * that names it. */
        TORIRS_LOG("editor: the world's loc table does not load: %s\n", err);
        return;
    }
    if( !RSCache_NameIdsLoad(host->content_dir, "loc", &tree, err, (int)sizeof(err)) )
    {
        TORIRS_LOG("editor: the tree's loc table does not load: %s\n", err);
        RSCache_NameIdsFree(&ids);
        return;
    }
    for( int i = 0; i < ids.count; i++ )
    {
        if( ids.rows[i].pinned && !RSCache_NameIdsFind(&tree, ids.rows[i].name) )
            jl2_names_add(out, ids.rows[i].name, (int)ids.rows[i].id);
    }
    RSCache_NameIdsFree(&tree);
    RSCache_NameIdsFree(&ids);
}

static int
jl2_is_name_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

/**
 * `text` with the loc of every LOC line rewritten: `to_ids` turns a name into
 * its id, otherwise an id the tables bind becomes its name. A name no table
 * binds fails the load (0, with `*out_line`): the square would otherwise open
 * without that loc and save without it.
 */
static int
jl2_translate(
    const struct jl2_names* names,
    const char* text,
    size_t length,
    int to_ids,
    struct EditorHost_Blob* out,
    int* out_line)
{
    size_t at = 0;
    size_t used = 0;
    size_t capacity = length + 64;
    int line = 0;
    char* buf = ToriMem_Alloc(ToriMem_Editor(), capacity);

    assert(buf);
    while( at < length )
    {
        size_t end = at;
        size_t colon;
        size_t tok;
        size_t tok_end;
        const char* replacement = NULL;
        char number[16];

        line++;
        while( end < length && text[end] != '\n' )
            end++;
        colon = at;
        while( colon < end && text[colon] != ':' )
            colon++;
        tok = colon + 1;
        while( tok < end && (text[tok] == ' ' || text[tok] == '\t') )
            tok++;
        tok_end = tok;
        while( tok_end < end && text[tok_end] != ' ' && text[tok_end] != '\t' && text[tok_end] != '\r' )
            tok_end++;
        if( colon < end && tok_end > tok && text[at] >= '0' && text[at] <= '9' )
        {
            if( to_ids && jl2_is_name_start(text[tok]) )
            {
                for( int i = 0; i < names->count && !replacement; i++ )
                    if( strlen(names->names[i]) == tok_end - tok
                        && memcmp(names->names[i], text + tok, tok_end - tok) == 0 )
                    {
                        snprintf(number, sizeof(number), "%d", names->ids[i]);
                        replacement = number;
                    }
                if( !replacement )
                {
                    ToriMem_Free(ToriMem_Editor(), buf);
                    *out_line = line;
                    return 0;
                }
            }
            else if( !to_ids && text[tok] >= '0' && text[tok] <= '9' )
            {
                int id = atoi(text + tok);

                for( int i = 0; i < names->count && !replacement; i++ )
                    if( names->ids[i] == id )
                        replacement = names->names[i];
            }
        }
        if( !replacement )
        {
            tok = end;
            tok_end = end;
        }
        {
            size_t need = (tok - at) + (replacement ? strlen(replacement) : 0) + (end - tok_end) + 1;

            if( used + need + 1 > capacity )
            {
                capacity = (used + need + 1) * 2;
                buf = ToriMem_Realloc(ToriMem_Editor(), buf, capacity);
                assert(buf);
            }
            memcpy(buf + used, text + at, tok - at);
            used += tok - at;
            if( replacement )
            {
                memcpy(buf + used, replacement, strlen(replacement));
                used += strlen(replacement);
            }
            memcpy(buf + used, text + tok_end, end - tok_end);
            used += end - tok_end;
            if( end < length )
                buf[used++] = '\n';
        }
        at = end + 1;
    }
    buf[used] = '\0';
    out->data = buf;
    out->size = used;
    return 1;
}


/** A loaded `.jl2` (`blob`, read from `relative`) with its loc names turned
 *  into ids. An empty blob stays empty. */
static enum EditorHost_Status
jl2_load_ids(
    const struct local_host* host,
    const char* relative,
    struct EditorHost_Blob* blob)
{
    struct jl2_names names;
    struct EditorHost_Blob ids = { NULL, 0 };
    int line = 0;
    int ok;

    if( !blob->data )
        return EDITOR_HOST_OK;
    jl2_names_load(host, relative, &names);
    ok = jl2_translate(&names, blob->data, blob->size, 1, &ids, &line);
    jl2_names_free(&names);
    Editor_HostBlobFree(blob);
    if( !ok )
    {
        TORIRS_ERR("editor: %s line %d: a loc name no loc table binds\n", relative, line);
        return EDITOR_HOST_IO_ERROR;
    }
    *blob = ids;
    return EDITOR_HOST_OK;
}

/** Write `.jl2` text (ids) to `path` (`relative` under the content root) with
 *  the tree's own locs written by name. */
static enum EditorHost_Status
jl2_save_named(
    const struct local_host* host,
    const char* relative,
    const char* path,
    const char* text,
    size_t length)
{
    struct jl2_names names;
    struct EditorHost_Blob named = { NULL, 0 };
    enum EditorHost_Status status;
    int line = 0;

    jl2_names_load(host, relative, &names);
    jl2_translate(&names, text, length, 0, &named, &line);
    jl2_names_free(&names);
    status = write_file_atomic(host, path, named.data, named.size);
    Editor_HostBlobFree(&named);
    return status;
}

static enum EditorHost_Status
local_square_load(
    void* user_data,
    int map_x,
    int map_z,
    struct EditorHost_Blob* out_jm2,
    struct EditorHost_Blob* out_jl2)
{
    struct local_host* host = user_data;
    char path[1200];
    enum EditorHost_Status status;

    assert(host);
    assert(out_jm2);
    assert(out_jl2);

    square_path(host, path, sizeof(path), map_x, map_z, "jm2");
    status = read_whole_file(path, out_jm2);
    if( status != EDITOR_HOST_OK )
        return status;

    /* A square with no scenery ships no `.jl2`, so an absent one is data, not
     * a failure — it comes back as an empty blob and parses to zero locs. */
    square_path(host, path, sizeof(path), map_x, map_z, "jl2");
    read_whole_file(path, out_jl2);
    return jl2_load_ids(host, "maps/", out_jl2);
}

static enum EditorHost_Status
local_square_save(
    void* user_data,
    int map_x,
    int map_z,
    const char* jm2_text,
    size_t jm2_length,
    const char* jl2_text,
    size_t jl2_length)
{
    struct local_host* host = user_data;
    char path[1200];
    enum EditorHost_Status status;

    assert(host);

    if( host->lock_path[0] == '\0' )
    {
        TORIRS_ERR("editor: refusing to save without the session lock\n");
        return EDITOR_HOST_LOCKED;
    }

    if( jm2_text )
    {
        square_path(host, path, sizeof(path), map_x, map_z, "jm2");
        status = write_file_atomic(host, path, jm2_text, jm2_length);
        if( status != EDITOR_HOST_OK )
            return status;
    }
    if( jl2_text )
    {
        square_path(host, path, sizeof(path), map_x, map_z, "jl2");
        status = jl2_save_named(host, "maps/", path, jl2_text, jl2_length);
        if( status != EDITOR_HOST_OK )
            return status;
    }
    return EDITOR_HOST_OK;
}

/**
 * Single-writer lock over the content tree.
 *
 * Exclusive-create on a lockfile: whoever makes it owns the tree. This is what
 * keeps two editor sessions — or an editor and a content-watching rebake —
 * from interleaving writes into the same squares. A session that cannot take
 * it still runs; it just cannot save.
 *
 * The file says who holds it, one `key value` line each:
 *
 *     pid 43893
 *     since 1762100533
 *     cmd /Users/me/3draster/src/torirs --manifest manifests/...
 *
 * so a session that finds it taken can name the holder, and a holder that
 * died without releasing it (a crash, a kill -9) does not lock the tree
 * forever: a lock whose pid no longer runs is moved aside and taken
 * (2026-11-02: a dead editor's lock left the owner's window read-only, and
 * the RUN message named nobody).
 */

/** This process's command line, space-joined, "" when it cannot be read. */
static void
lock_own_command(
    char* out,
    size_t out_size)
{
    size_t at = 0;

    out[0] = '\0';
#if defined(__APPLE__)
    {
        int const argc = *_NSGetArgc();
        char** const argv = *_NSGetArgv();
        for( int i = 0; i < argc && argv && argv[i]; i++ )
        {
            int const wrote = snprintf(out + at, out_size - at, "%s%s", i ? " " : "", argv[i]);
            if( wrote < 0 || (size_t)wrote >= out_size - at )
                break;
            at += (size_t)wrote;
        }
    }
#elif defined(__linux__)
    {
        FILE* file = fopen("/proc/self/cmdline", "rb");
        if( file )
        {
            size_t got = fread(out, 1, out_size - 1, file);
            fclose(file);
            for( size_t i = 0; i < got; i++ )
            {
                if( out[i] == '\0' )
                    out[i] = ' ';
            }
            while( got > 0 && out[got - 1] == ' ' )
                got--;
            out[got] = '\0';
        }
    }
#elif defined(_WIN32)
    (void)at;
    snprintf(out, out_size, "%s", GetCommandLineA());
#else
    (void)at;
    (void)out_size;
#endif
    /* One line in the lockfile: a newline in an argument would end it. */
    for( char* p = out; *p; p++ )
    {
        if( *p == '\n' || *p == '\r' )
            *p = ' ';
    }
}

/** What runs as `pid` (its executable), for a lockfile that names no cmd. */
static void
lock_process_command(
    long pid,
    char* out,
    size_t out_size)
{
    out[0] = '\0';
#if defined(__APPLE__)
    {
        char path[PROC_PIDPATHINFO_MAXSIZE];
        if( proc_pidpath((int)pid, path, sizeof(path)) > 0 )
            snprintf(out, out_size, "%s", path);
    }
#elif defined(__linux__)
    {
        char path[64];
        FILE* file;
        snprintf(path, sizeof(path), "/proc/%ld/cmdline", pid);
        file = fopen(path, "rb");
        if( file )
        {
            size_t got = fread(out, 1, out_size - 1, file);
            fclose(file);
            for( size_t i = 0; i < got; i++ )
            {
                if( out[i] == '\0' )
                    out[i] = ' ';
            }
            out[got] = '\0';
        }
    }
#elif defined(_WIN32)
    {
        /* Vista and later: resolved at run time, because the XP lane
         * (_WIN32_WINNT 0x0501) has neither the declaration nor the call, and
         * a direct reference kept win32 from building at all. On XP the
         * holder's command stays unnamed; its pid is still shown. */
        typedef BOOL(WINAPI * QueryImageFn)(HANDLE, DWORD, LPSTR, PDWORD);
        HMODULE const kernel = GetModuleHandleA("kernel32.dll");
        QueryImageFn const query =
            kernel ? (QueryImageFn)(void (*)(void))GetProcAddress(kernel, "QueryFullProcessImageNameA") : NULL;
        /* PROCESS_QUERY_LIMITED_INFORMATION, which the XP headers lack too. */
        HANDLE process = query ? OpenProcess(0x1000, FALSE, (DWORD)pid) : NULL;
        if( process )
        {
            DWORD length = (DWORD)out_size;
            if( !query(process, 0, out, &length) )
                out[0] = '\0';
            CloseHandle(process);
        }
    }
#else
    (void)pid;
    (void)out_size;
#endif
}

/** The holder a lockfile's text names. `pid` 0 when it names none. */
struct lock_holder
{
    long pid;
    long long since;
    char cmd[400];
};

static void
lock_parse(
    const char* text,
    struct lock_holder* out)
{
    const char* line = text;

    memset(out, 0, sizeof(*out));
    while( line && *line )
    {
        const char* end = strchr(line, '\n');
        size_t const length = end ? (size_t)(end - line) : strlen(line);
        if( length > 4 && strncmp(line, "pid ", 4) == 0 )
            out->pid = strtol(line + 4, NULL, 10);
        else if( length > 6 && strncmp(line, "since ", 6) == 0 )
            out->since = strtoll(line + 6, NULL, 10);
        else if( length > 4 && strncmp(line, "cmd ", 4) == 0 )
            snprintf(out->cmd, sizeof(out->cmd), "%.*s", (int)(length - 4), line + 4);
        line = end ? end + 1 : NULL;
    }
}

/** Read the lockfile at `path` (at most a few hundred bytes are meaningful).
 *  0 when it cannot be read. */
static int
lock_read(
    const char* path,
    struct lock_holder* out)
{
    char text[1024];
    FILE* file = fopen(path, "rb");
    size_t got;

    memset(out, 0, sizeof(*out));
    if( !file )
        return 0;
    got = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[got] = '\0';
    lock_parse(text, out);
    return 1;
}

/** 1 when `pid` names a running process (a process of another user counts:
 *  it runs, we just may not signal it). */
static int
lock_pid_alive(long pid)
{
#if defined(_WIN32)
    HANDLE process;
    DWORD code = 0;
    int alive;

    if( pid <= 0 )
        return 1; /* names nobody: not ours to judge */
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if( !process )
        return GetLastError() == ERROR_ACCESS_DENIED; /* runs, as another user */
    alive = !GetExitCodeProcess(process, &code) || code == STILL_ACTIVE;
    CloseHandle(process);
    return alive;
#elif defined(__EMSCRIPTEN__)
    (void)pid;
    return 1; /* no way to ask: never call a lock stale */
#else
    if( pid <= 0 )
        return 1; /* names nobody: not ours to judge */
    if( kill((pid_t)pid, 0) == 0 )
        return 1;
    return errno != ESRCH;
#endif
}

/** "pid 43893 (torirs --manifest ..., since 16:22)" for a person. */
static void
lock_describe(
    const struct lock_holder* holder,
    char* out,
    size_t out_size)
{
    char cmd[400];
    char since[48];
    const char* shown;

    snprintf(cmd, sizeof(cmd), "%s", holder->cmd);
    if( !cmd[0] && holder->pid > 0 )
        lock_process_command(holder->pid, cmd, sizeof(cmd));
    /* The executable's directory says nothing a person needs: torirs, not
     * /Users/.../src/torirs. */
    shown = cmd;
    {
        const char* space = strchr(cmd, ' ');
        const char* slash = NULL;
        for( const char* p = cmd; *p && (!space || p < space); p++ )
        {
            if( *p == '/' )
                slash = p;
        }
        if( slash )
            shown = slash + 1;
    }
    since[0] = '\0';
    if( holder->since > 0 )
    {
        time_t const at = (time_t)holder->since;
        time_t const now = time(NULL);
        struct tm then_tm;
        struct tm now_tm;
#if defined(_WIN32)
        localtime_s(&then_tm, &at);
        localtime_s(&now_tm, &now);
#else
        localtime_r(&at, &then_tm);
        localtime_r(&now, &now_tm);
#endif
        if( then_tm.tm_year == now_tm.tm_year && then_tm.tm_yday == now_tm.tm_yday )
            strftime(since, sizeof(since), "since %H:%M", &then_tm);
        else
            strftime(since, sizeof(since), "since %b %d %H:%M", &then_tm);
    }
    if( holder->pid <= 0 )
        snprintf(out, out_size, "an unnamed holder (the lockfile names no pid)");
    else if( shown[0] && since[0] )
        snprintf(out, out_size, "pid %ld (%.160s%s, %s)", holder->pid, shown,
            strlen(shown) > 160 ? "..." : "", since);
    else if( shown[0] )
        snprintf(out, out_size, "pid %ld (%.160s%s)", holder->pid, shown, strlen(shown) > 160 ? "..." : "");
    else if( since[0] )
        snprintf(out, out_size, "pid %ld (%s)", holder->pid, since);
    else
        snprintf(out, out_size, "pid %ld", holder->pid);
}

/** Make the lockfile. 1 taken, 0 it exists (errno EEXIST) or cannot be made. */
static int
lock_create(const char* path)
{
    char note[600];
    char cmd[440];
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    int length;

    if( fd < 0 )
        return 0;
    lock_own_command(cmd, sizeof(cmd));
    length = snprintf(note, sizeof(note), "pid %ld\nsince %lld\ncmd %s\n", (long)getpid(),
        (long long)time(NULL), cmd);
    if( length > 0 )
        (void)!write(fd, note, (size_t)(length < (int)sizeof(note) ? length : (int)sizeof(note) - 1));
    close(fd);
    return 1;
}

static enum EditorHost_Status
local_session(
    void* user_data,
    int acquire)
{
    struct local_host* host = user_data;
    char path[1100];
    struct lock_holder holder;

    assert(host);

    if( host->lock_file[0] )
        snprintf(path, sizeof(path), "%s", host->lock_file);
    else
        snprintf(path, sizeof(path), "%s/.editor-session.lock", host->content_dir);

    if( !acquire )
    {
        if( host->lock_path[0] != '\0' )
        {
            remove(host->lock_path);
            host->lock_path[0] = '\0';
        }
        return EDITOR_HOST_OK;
    }

    host->lock_holder[0] = '\0';
    if( lock_create(path) )
    {
        snprintf(host->lock_path, sizeof(host->lock_path), "%s", path);
        return EDITOR_HOST_OK;
    }

    if( !lock_read(path, &holder) )
    {
        /* Gone between the create and the read (its holder released it), or
         * unreadable: one more try, then report what is there. */
        if( lock_create(path) )
        {
            snprintf(host->lock_path, sizeof(host->lock_path), "%s", path);
            return EDITOR_HOST_OK;
        }
        snprintf(host->lock_holder, sizeof(host->lock_holder),
            "%s is held (%s exists and cannot be read)", host->lock_label[0] ? host->lock_label : host->content_dir,
            path);
        return EDITOR_HOST_LOCKED;
    }

    if( holder.pid > 0 && !lock_pid_alive(holder.pid) )
    {
        /* Its holder is dead. Move it aside rather than remove it, and check
         * the moved file is the one judged: a second session reclaiming the
         * same stale lock may already have replaced it with its own live one,
         * which must go back. */
        char aside[1200];
        struct lock_holder moved;
        char who[512];
        snprintf(aside, sizeof(aside), "%s.stale.%ld", path, (long)getpid());
        lock_describe(&holder, who, sizeof(who));
        if( rename(path, aside) == 0 )
        {
            if( lock_read(aside, &moved) && moved.pid == holder.pid && moved.since == holder.since )
            {
                remove(aside);
                TORIRS_LOG("editor: %s held a stale lock (%s no longer runs); removed it\n",
                    host->lock_label[0] ? host->lock_label : host->content_dir, who);
                if( lock_create(path) )
                {
                    snprintf(host->lock_path, sizeof(host->lock_path), "%s", path);
                    return EDITOR_HOST_OK;
                }
            }
            else
                (void)rename(aside, path);
        }
        if( !lock_read(path, &holder) )
            memset(&holder, 0, sizeof(holder));
    }

    {
        char who[512];
        lock_describe(&holder, who, sizeof(who));
        snprintf(host->lock_holder, sizeof(host->lock_holder), "%s is held by %s",
            host->lock_label[0] ? host->lock_label : host->content_dir, who);
    }
    return EDITOR_HOST_LOCKED;
}

static void
local_free(void* user_data)
{
    struct local_host* host = user_data;

    if( !host )
        return;

    /* Never strand the lock: a session that dies holding it would lock every
     * later one out of a tree nobody is editing. */
    if( host->lock_path[0] != '\0' )
        remove(host->lock_path);
    /* A walk in flight owns `fresh` until it lands. */
    scripted_spawns_land(host, 1);
    if( host->spawns.built )
        Editor_SpawnFree(&host->spawns.rows);
    ToriMem_Free(ToriMem_Editor(), host);
}

static enum EditorHost_Status
make_parents(
    const struct local_host* host,
    const char* relative);

static enum EditorHost_Status
local_spawn_save(
    void* user_data,
    int map_x,
    int map_z,
    const char* text,
    size_t length)
{
    struct local_host* host = user_data;
    char dir[1200];
    char path[1300];
    enum EditorHost_Status status;
    int existed;

    assert(host);

    if( host->lock_path[0] == '\0' )
    {
        TORIRS_ERR("editor: refusing to save without the session lock\n");
        return EDITOR_HOST_LOCKED;
    }

    {
        char key[EDITOR_DOC_KEY_MAX];
        char rel[600];

        Editor_SquareKey(key, map_x, map_z);
        if( !Editor_HostDocPath(host->content_dir, EDITOR_DOC_SPAWN, key, 0, rel, sizeof(rel)) )
            return EDITOR_HOST_REFUSED;
        snprintf(path, sizeof(path), "%s/%s", host->content_dir, rel);
    }
    /* absent == no edited spawns; missing is already that */
    /* null-sentinel: NULL text removes the file */
    existed = access(path, F_OK) == 0;
    if( !text || length == 0 )
    {
        status = host_remove(host, path);
        if( status == EDITOR_HOST_OK && existed )
            list_note_file(host, path + strlen(host->content_dir) + 1, 0, NULL);
        return status;
    }

    /* mkdir -p the file's folders (the guard first, as make_parents does). */
    status = make_parents(host, path + strlen(host->content_dir) + 1);
    if( status != EDITOR_HOST_OK )
        return status;
    (void)dir;

    status = write_file_atomic(host, path, text, length);
    if( status == EDITOR_HOST_OK && !existed )
        list_note_file(host, path + strlen(host->content_dir) + 1, 1, NULL);
    return status;
}

/* ---- where what the editor makes for the server goes ---------------------- */

/* The revision of the tree the last local host was opened on: what a window
 * with no content tree of its own (a panel) reads the tree's revision from.
 * Written on the opening thread before any walk starts. */
static char g_local_tree_rev[EDITOR_HOST_SERVER_ROOT_MAX];

int
Editor_HostTreeRevision(
    const char* content_dir,
    char* out,
    size_t out_size)
{
    char rev[128];

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    /* null-sentinel: NULL is the tree the last local host was opened on */
    if( content_dir )
    {
        if( !RSCache_TreeRev(content_dir, rev, sizeof(rev)) )
            return 0;
    }
    else
        snprintf(rev, sizeof(rev), "%s", g_local_tree_rev);
    if( !rev[0] || strlen(rev) >= out_size )
        return 0;
    snprintf(out, out_size, "%s", rev);
    return 1;
}

int
Editor_HostServerRoot(
    const char* content_dir,
    char* out,
    size_t out_size)
{
    const char* name = NULL;
    char rev[128];

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( Editor_AllocActiveWorld() )
        name = Editor_AllocActiveWorld();
    else if( Editor_AllocPackRevconfig()[0] )
        /* A labelled revision: its own folder, server/scripts/<name>, the one
         * its script.packsources lists. Also a world whose folder this process
         * could not look for (no content tree): its name is its folder's. */
        name = Editor_AllocPackRevconfigLabel();
    else if( Editor_HostTreeRevision(content_dir, rev, sizeof(rev)) )
        name = rev;
    if( !name || !name[0] || strlen(name) >= EDITOR_HOST_SERVER_ROOT_MAX || strlen(name) >= out_size )
        return 0;
    snprintf(out, out_size, "%s", name);
    return 1;
}

/* ---- documents by (kind, key) -------------------------------------------- */


/*
 * A plain record key "<type>:<name>" (no '@') is the record's BASE block, and
 * where it is comes from the open revconfig's lists (editor_records.h), never
 * a fixed path, on either layout of the revision:
 *
 *   `from`   where the block's text is now: the one listed file that states
 *            it (a record is stated once, whole: cachepack refuses a second
 *            block): the revision's home, its dump
 *            server/scripts/<rev>/_unpack/all.<type>, a world's version of a
 *            revision file, or the world's own record file. "" when no listed
 *            file does (a new record).
 *   `write`  where a save puts it:
 *     on the revision itself: `from`; a record of the DUMP is organized by
 *            the save (`organize`): its whole block goes to its home
 *            (Editor_RecordsHomeFor) and leaves the dump, which is then what
 *            `cachepack unpack --organized` regenerates; a new record goes to
 *            its home (the export, while the list names one).
 *     on a world (THE RULE, the owner's 2026-12-15): the record's file is
 *            the one its lists name that states it. When that file is in the
 *            world's place (editor_worldfile.h Editor_WorldFileInPlace, the
 *            layout's one rule) the save writes into it, whoever else's lists
 *            name it (they name it, so they get the change). When it is in
 *            another world's place -- the revision's or another world's --
 *            the save makes the world a new file with that whole file's
 *            blocks (`whole_copy`, Editor_WorldFileNew: the same relative
 *            path in the world's place, or the next of its paths when that
 *            one is taken by a file the world's list does not name), and its
 *            list line takes that file's, with the version note above it
 *            (provenance only); the other world's file and lists never
 *            change. When the world's list already names the new path, the
 *            other file's blocks join it (`append`) and the other file's line
 *            goes. A record in the revision's raw dump or old export (every
 *            record of its type) is refused: organize it in the revision
 *            first. A record no listed file states is the world's new record
 *            (EDITOR_WORLDFILE_RECORD). Never a write into another world's
 *            file, never a second statement of one
 *            name.
 */
struct cfg_base
{
    char from[EDITOR_RECORDS_PATH_MAX];
    char write[EDITOR_RECORDS_PATH_MAX];
    int whole_copy;
    int append;
    int organize;
};

static int
cfg_base_files(
    const char* content_dir,
    const char* key,
    struct cfg_base* out)
{
    const char* colon = strchr(key, ':');
    const char* name = colon + 1;
    const char* world = Editor_RecordsWorld();
    struct Editor_RecordsPlace places[16];
    int type;
    int count;
    int base = -1;
    char rev[128];

    assert(colon);
    memset(out, 0, sizeof(*out));
    type = Editor_RecordsType(key, (size_t)(colon - key));
    if( type < 0 || !Editor_RecordsRevision(content_dir, rev, sizeof(rev)) )
        return 0;
    count = Editor_RecordsWhere(content_dir, type, name, places, 16);
    for( int i = 0; i < count && base < 0; i++ )
        if( places[i].rank == 0 )
            base = i;
    if( !world )
    {
        if( base >= 0 )
        {
            snprintf(out->from, sizeof(out->from), "%s", places[base].rel);
            if( !Editor_RecordsIsDump(places[base].rel) )
            {
                snprintf(out->write, sizeof(out->write), "%s", places[base].rel);
                return 1;
            }
            out->organize = 1;
        }
        return Editor_RecordsHomeFor(content_dir, type, name, out->write, sizeof(out->write));
    }
    /* A file in the world's place: in place, whoever else's lists name it. */
    for( int i = 0; i < count; i++ )
        if( Editor_WorldFileInPlace(places[i].rel, world) )
        {
            snprintf(out->from, sizeof(out->from), "%s", places[i].rel);
            snprintf(out->write, sizeof(out->write), "%s", places[i].rel);
            return 1;
        }
    if( count > 0 )
    {
        const char* rel = places[0].rel;

        snprintf(out->from, sizeof(out->from), "%s", rel);
        if( Editor_RecordsIsDump(rel) || Editor_RecordsIsExport(rel) )
        {
            TORIRS_ERR("editor: %s is in %s, which states every record of its type: %s would have its own file of "
                       "the file that holds the record, so organize the record first (open %s and save it there)\n",
                key, rel, world, rev);
            return 0;
        }
        /* A file in another world's place: the world gets a new one in its
         * own place. The first path that is the world's listed file (its
         * blocks join it) or free. */
        for( int attempt = 0; attempt < 10; attempt++ )
        {
            char path[2200];

            if( !Editor_WorldFileNew(world, rel, attempt, out->write, sizeof(out->write)) )
                break;
            if( strcmp(out->write, rel) == 0 )
                continue;
            if( Editor_RecordsListed(content_dir, out->write) )
            {
                out->whole_copy = 1;
                out->append = 1;
                return 1;
            }
            snprintf(path, sizeof(path), "%s/%s", content_dir, out->write);
            if( access(path, F_OK) == 0 )
                continue;
            out->whole_copy = 1;
            return 1;
        }
        out->write[0] = '\0';
        TORIRS_ERR("editor: %s is stated in %s, in another world's place, and %s has no free path for a file of "
                   "its own\n",
            key, rel, world);
        return 0;
    }
    /* No listed file states it: the world's new record. */
    {
        char type[32];

        snprintf(type, sizeof(type), "%.*s", (int)(colon - key), key);
        return Editor_WorldFile(world, EDITOR_WORLDFILE_RECORD, name, type, out->write, sizeof(out->write));
    }
}

int
Editor_HostDocPath(
    const char* content_dir,
    enum Editor_DocKind kind,
    const char* key,
    int part,
    char* out,
    size_t out_size)
{
    int written;

    assert(content_dir);
    assert(key);
    assert(out);
    assert(out_size > 0);

    out[0] = '\0';
    switch( kind )
    {
    case EDITOR_DOC_SQUARE:
    {
        char storage[EDITOR_DOC_STORAGE_MAX];
        char bare[EDITOR_DOC_KEY_MAX];
        static char const* const extensions[] = { "jm2", "jl2", "filepack" };

        /* A scratch square has no file: it is placed, never saved. */
        if( part < 0 || part > 2 || !Editor_DocSplitSquareKey(key, storage, bare)
            || Editor_DocStorageIsScratch(storage) )
            return 0;
        written = snprintf(out, out_size, "%s/%s.%s",
            storage[0] && strcmp(storage, "maps") != 0 ? storage : Editor_DocTreeAssetDir(content_dir, "maps"),
            bare, extensions[part]);
        break;
    }
    case EDITOR_DOC_SPAWN:
        if( part != 0 || !Editor_DocKeyValid(kind, key) )
            return 0;
    {
        char root[EDITOR_HOST_SERVER_ROOT_MAX];

        if( part != 0 || !Editor_DocKeyValid(kind, key) )
            return 0;
        /* The edited spawns of the world being edited live in its own server
         * folder, and the save names the file in that world's spawn.packsources:
         * a square edited on torirs is spawned by torirs (and by any world
         * whose list names the file), never by osrs243. */
        if( !Editor_HostServerRoot(content_dir, root, sizeof(root)) )
            return 0;
        written = Editor_WorldFile(root, EDITOR_WORLDFILE_SPAWN, key, NULL, out, out_size) ? (int)strlen(out) : -1;
        break;
    }
    case EDITOR_DOC_CFG:
    {
        const char* colon = strchr(key, ':');
        const char* overlay;
        if( part != 0 || !Editor_DocKeyValid(kind, key) || !colon )
            return 0;
        /* "<type>:<name>@<overlay>": the block lives in that server overlay. */
        overlay = Editor_CfgKeyOverlay(key);
        if( overlay && strncmp(overlay, "world:", 6) == 0 )
            /* A world's own record: configs/<world>/<file> (editor_alloc.h). */
            written = snprintf(out, out_size, "configs/%s", overlay + 6);
        else if( overlay )
            written = snprintf(out, out_size, "server/scripts/%s", overlay);
        else
        {
            /* The record's base block, where the open revconfig's lists say
             * (cfg_base_files): the file a save writes. */
            struct cfg_base base;

            if( !cfg_base_files(content_dir, key, &base) )
                return 0;
            written = snprintf(out, out_size, "%s", base.write);
        }
        break;
    }
    case EDITOR_DOC_IFACE:
        if( part != 0 || !Editor_DocKeyValid(kind, key) )
            return 0;
        /* Where the world's (else the tree's) pack line says: the folder of
         * the cache that first had its bytes, or the world's own. */
        return Editor_DocTreeAssetPath(content_dir, Editor_AllocActiveWorld(), "interfaces", key + 3, "if", out, out_size);
        break;
    case EDITOR_DOC_AREAS:
        /* The named areas and square collections: in the content tree so
         * the team shares them, outside every pack input (editor_areas.h). */
        if( part != 0 || !Editor_DocKeyValid(kind, key) )
            return 0;
        written = snprintf(out, out_size, "editor/areas.txt");
        break;
    case EDITOR_DOC_PALETTES:
        /* The catalog palettes: beside the areas, for the same reasons
         * (editor_palette.h). */
        if( part != 0 || !Editor_DocKeyValid(kind, key) )
            return 0;
        written = snprintf(out, out_size, "editor/palettes.txt");
        break;
    case EDITOR_DOC_SCENES:
        /* The scenes: beside the areas and the palettes (editor_scenes.h). */
        if( part != 0 || !Editor_DocKeyValid(kind, key) )
            return 0;
        written = snprintf(out, out_size, "editor/scenes.txt");
        break;
    case EDITOR_DOC_TEXT:
        if( part != 0 || !Editor_DocKeyValid(kind, key) )
            return 0;
        if( strncmp(key, "rs2:", 4) == 0 )
            written = snprintf(out, out_size, "server/scripts/%s", key + 4);
        else if( strncmp(key, "cs2:", 4) == 0 )
            return Editor_DocTreeAssetPath(content_dir, Editor_AllocActiveWorld(), "scripts", key + 4, "cs2", out, out_size);
        else if( strncmp(key, "pack:", 5) == 0 )
        {
            /* The tree's own revision folder: there is no pack/ root. */
            char rev[128];

            if( !RSCache_TreeRev(content_dir, rev, sizeof(rev)) )
                return 0;
            written = snprintf(out, out_size, "pack/%s/%s", rev, key + 5);
        }
        else if( strncmp(key, "table:", 6) == 0 )
        {
            /* A world's id table of a namespace (editor_alloc.h). */
            const char* slash = strchr(key + 6, '/');

            written = snprintf(out, out_size, "pack/%.*s/%s.pack", (int)(slash - (key + 6)), key + 6, slash + 1);
        }
        else if( strncmp(key, "fields:", 7) == 0 )
            written = snprintf(out, out_size, "fields/%s", key + 7);
        else if( strncmp(key, "sources:", 8) == 0 )
            /* A world's script list (a version's line and note). */
            written = snprintf(out, out_size, "pack/%s/script.packsources", key + 8);
        else if( strncmp(key, "editor:", 7) == 0 )
            /* editor/favourites.txt, outside every pack input like the
             * areas and the palettes (editor_favourites.h). */
            written = snprintf(out, out_size, "editor/%s", key + 7);
        else if( strncmp(key, "stamp:", 6) == 0 )
            written = snprintf(out, out_size, "editor/stamps/%s.stamp", key + 6);
        else if( strcmp(key, "stamps:index") == 0 )
            written = snprintf(out, out_size, "editor/stamps/index.txt");
        else if( strncmp(key, "wma:", 4) == 0 )
        {
            /* A world-map area file (editor_wma.h), under worldmap/areas/,
             * where the catalog's atlas reader looks for every .wma (it walks
             * the folder recursively). An area the editor writes is authored,
             * not a Jagex asset: a world's goes in the world's folder
             * (worldmap/areas/torirs/), never a revision's. */
            const char* world = Editor_AllocActiveWorld();

            if( world )
                written = snprintf(out, out_size, "worldmap/areas/%s/%s.wma", world, key + 4);
            else
                written = snprintf(out, out_size, "worldmap/areas/%s.wma", key + 4);
        }
        else if( strncmp(key, "stats:", 6) == 0 )
            /* An npc's stats ledger (editor_npcstats.h). */
            written = snprintf(out, out_size, "npc_stats/%s.stats", key + 6);
        else if( strncmp(key, "move:", 5) == 0 )
            /* An npc's movement ledger (editor_npc.h). */
            written = snprintf(out, out_size, "npc_movement/%s.move", key + 5);
        else
            return 0;
        break;
    default:
        return 0;
    }
    return written > 0 && (size_t)written < out_size;
}

/** The `[name]` block of a CFG key inside the file text: from its header line
 *  to the next header (or EOF). Returns 0 when the record is not there. */
static int
cfg_block_extent(
    const char* text,
    size_t length,
    const char* key,
    size_t* out_start,
    size_t* out_end)
{
    const char* name = strchr(key, ':') + 1;
    /* An overlay key's record name stops at its '@'. */
    size_t name_length = strchr(name, '@') ? (size_t)(strchr(name, '@') - name) : strlen(name);
    size_t at = 0;

    while( at < length )
    {
        const char* newline = memchr(text + at, '\n', length - at);
        size_t stop = newline ? (size_t)(newline - text) : length;
        size_t content = stop;

        if( content > at && text[content - 1] == '\r' )
            content--;
        if( content - at == name_length + 2 && text[at] == '[' && text[content - 1] == ']'
            && memcmp(text + at + 1, name, name_length) == 0 )
        {
            size_t next = newline ? stop + 1 : length;
            while( next < length )
            {
                const char* nl = memchr(text + next, '\n', length - next);
                if( text[next] == '[' )
                    break;
                next = nl ? (size_t)(nl - text) + 1 : length;
            }
            *out_start = at;
            *out_end = next;
            return 1;
        }
        at = newline ? stop + 1 : length;
    }
    return 0;
}

/*
 * "spawns:m<x>_<z>": the rows of the square from every .spawn file that is
 * neither the generated areas/world one nor the edited one -- the files quests
 * and skills keep in their own configs/. A read-only document cut from the
 * snapshot (struct scripted_spawns) of the tree as it stands, so a new file
 * needs no index. Suppression rows in those files are not listed: they hide a
 * spawn, they are not one.
 *
 * Only what the server of the world being edited spawns is read: the files
 * its pack/<world>/spawn.packsources names, so a square edited on torirs is never
 * previewed on osrs243. With no pack revconfig (the tree itself) the tree's
 * revision's list is read (pack/<rev>/spawn.packsources): no folder is
 * walked, and no marker file in one decides anything.
 */
struct scripted_spawns_skip
{
    /** "<rev>/areas/world": the generated document (Editor_SpawnGeneratedKey). */
    char generated[EDITOR_HOST_SERVER_ROOT_MAX + 16];
    /** "<root>/areas/edited": the edited document (Editor_HostDocPath). */
    char edited[EDITOR_HOST_SERVER_ROOT_MAX + 16];
};

/* One .spawn file's rows into `out`, its suppressions too: they hide
 * spawns on the server from whichever listed file they are in (no folder
 * makes a file's rows mean more). */
static void
scripted_spawns_file(
    const char* path,
    struct Editor_SpawnFile* out)
{
    struct EditorHost_Blob blob = { NULL, 0 };
    struct Editor_SpawnFile file;

    if( read_whole_file(path, &blob) != EDITOR_HOST_OK )
        return;
    Editor_SpawnInit(&file);
    if( Editor_SpawnParse(&file, blob.data, blob.size).ok )
    {
        for( int i = 0; i < file.line_count; i++ )
        {
            const struct Editor_SpawnRow* row = &file.lines[i].row;
            if( file.lines[i].kind == EDITOR_SPAWN_LINE_ROW )
                (void)Editor_SpawnInsert(out, row);
        }
    }
    else
        TORIRS_ERR("editor: %s does not parse; its spawns are not previewed\n", path);
    Editor_SpawnFree(&file);
    Editor_HostBlobFree(&blob);
}

/** 1 when `rel` (under server/scripts) is `folder` or inside it. */
static int
spawns_rel_under(
    const char* rel,
    const char* folder)
{
    size_t const n = strlen(folder);

    return n > 0 && strncmp(rel, folder, n) == 0 && (rel[n] == '\0' || rel[n] == '/');
}

/** The .spawn files the open revconfig's pack/<world>/spawn.packsources names
 *  (it names every file the world spawns from; with no pack revconfig the
 *  tree's revision's list), read into `out`; the generated and the edited
 *  documents of `skip` are documents of their own. Returns the number of
 *  files read. */
static int
scripted_spawns_listed(
    const struct local_host* host,
    const struct scripted_spawns_skip* skip,
    struct Editor_SpawnFile* out)
{
    static const char k_prefix[] = "server/scripts/";
    char name[EDITOR_HOST_SERVER_ROOT_MAX];
    char path[1400];
    struct EditorHost_Blob list = { NULL, 0 };
    int count = 0;

    if( Editor_AllocPackRevconfig()[0] )
        snprintf(name, sizeof(name), "%s", Editor_AllocPackRevconfigLabel());
    else if( !Editor_HostTreeRevision(host->content_dir, name, sizeof(name)) )
        return 0;
    snprintf(path, sizeof(path), "%s/pack/%s/spawn.packsources", host->content_dir, name);
    if( read_whole_file(path, &list) != EDITOR_HOST_OK )
    {
        /* Said, not skipped in silence: the preview would lack every
         * scripted spawn with nothing to say why. */
        TORIRS_ERR("editor: %s does not read: no scripted spawns are previewed (tools/revconfig_lists.py "
                   "convert writes it)\n", path);
        return 0;
    }
    for( size_t at = 0; at < list.size; )
    {
        size_t end;
        size_t next;
        char rel[1024];
        char file_path[2600];

        if( !list_line(list.data, list.size, at, &end, &next) || end - at <= sizeof(k_prefix) - 1
            || strncmp(list.data + at, k_prefix, sizeof(k_prefix) - 1) != 0 || end - at >= sizeof(rel) )
        {
            at = next;
            continue;
        }
        snprintf(rel, sizeof(rel), "%.*s", (int)(end - at - (sizeof(k_prefix) - 1)),
            list.data + at + sizeof(k_prefix) - 1);
        at = next;
        if( spawns_rel_under(rel, skip->generated) || spawns_rel_under(rel, skip->edited) )
            continue;
        snprintf(file_path, sizeof(file_path), "%s/server/scripts/%s", host->content_dir, rel);
        scripted_spawns_file(file_path, out);
        count++;
    }
    Editor_HostBlobFree(&list);
    return count;
}

static void
scripted_spawns_run(struct local_host* host)
{
    struct timespec t0;
    struct timespec t1;
    struct scripted_spawns_skip skip;
    char rev[EDITOR_HOST_SERVER_ROOT_MAX];
    char root[EDITOR_HOST_SERVER_ROOT_MAX];

    memset(&skip, 0, sizeof(skip));
    if( Editor_HostTreeRevision(host->content_dir, rev, sizeof(rev)) )
        snprintf(skip.generated, sizeof(skip.generated), "%s/areas/world", rev);
    if( Editor_HostServerRoot(host->content_dir, root, sizeof(root)) )
    {
        /* The open world's own edited spawns' folder (editor_worldfile.h):
         * the edited document shows those. */
        char spawn[EDITOR_HOST_SERVER_ROOT_MAX + 64];
        char* slash;
        if( Editor_WorldFile(root, EDITOR_WORLDFILE_SPAWN, "m0_0", NULL, spawn, sizeof(spawn))
            && Editor_WorldFileDocKey(spawn) && (slash = strrchr(spawn, '/')) != NULL )
        {
            *slash = '\0';
            snprintf(skip.edited, sizeof(skip.edited), "%s", Editor_WorldFileDocKey(spawn));
        }
    }

    clock_gettime(CLOCK_MONOTONIC, &t0);
    (void)scripted_spawns_listed(host, &skip, &host->spawns.fresh);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if( ToriTelemetry_DebugEnv("TORIRS_EDITOR_HOST_TRACE") )
        fprintf(stderr, "editor: scripted spawns walk of %s took %.1f ms (%d lines)\n", host->content_dir,
            (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6,
            host->spawns.fresh.line_count);
    /* Release: every write of the walk is visible to the landing's acquire. */
    __atomic_store_n(&host->spawns.done, 1, __ATOMIC_RELEASE);
}

#if LOCAL_SPAWNS_THREAD
static void*
scripted_spawns_thread_main(void* arg)
{
    scripted_spawns_run(arg);
    return NULL;
}
#endif

/** Start a walk, unless one is in flight. */
static void
scripted_spawns_start(struct local_host* host)
{
    struct scripted_spawns* spawns = &host->spawns;

    if( spawns->walking )
        return;
    Editor_SpawnInit(&spawns->fresh);
    spawns->walking = 1;
    spawns->done = 0;
#if LOCAL_SPAWNS_THREAD
    if( pthread_create(&spawns->thread, NULL, scripted_spawns_thread_main, host) == 0 )
    {
        spawns->thread_live = 1;
        return;
    }
#endif
    scripted_spawns_run(host);
}

/** A walk that has landed (or, with `wait`, the one in flight, joined)
 *  becomes the snapshot. */
static void
scripted_spawns_land(
    struct local_host* host,
    int wait)
{
    struct scripted_spawns* spawns = &host->spawns;

    if( !spawns->walking )
        return;
    if( !wait && !__atomic_load_n(&spawns->done, __ATOMIC_ACQUIRE) )
        return;
#if LOCAL_SPAWNS_THREAD
    if( spawns->thread_live )
    {
        pthread_join(spawns->thread, NULL);
        spawns->thread_live = 0;
    }
#endif
    assert(__atomic_load_n(&spawns->done, __ATOMIC_ACQUIRE));
    if( spawns->built )
        Editor_SpawnFree(&spawns->rows);
    spawns->rows = spawns->fresh;
    memset(&spawns->fresh, 0, sizeof(spawns->fresh));
    spawns->built = 1;
    spawns->walked_at = time(NULL);
    spawns->walking = 0;
}

static enum EditorHost_Status
scripted_spawns_load(
    struct local_host* host,
    const char* key,
    struct EditorHost_Blob* out_blob)
{
    struct scripted_spawns* spawns = &host->spawns;
    struct Editor_SpawnFile out;
    int map_x;
    int map_z;
    size_t size;

    if( sscanf(key + 7, "m%d_%d", &map_x, &map_z) != 2 )
        return EDITOR_HOST_REFUSED;
    /* The snapshot: the first ask waits for the walk the open started (or
     * runs it); a later one answers from what stands and, once the snapshot
     * is old enough, starts the next walk for the asks after it. */
    scripted_spawns_land(host, 0);
    if( !spawns->built )
    {
        scripted_spawns_start(host);
        scripted_spawns_land(host, 1);
    }
    else if( !spawns->walking && time(NULL) - spawns->walked_at >= LOCAL_SPAWNS_REFRESH_S )
        scripted_spawns_start(host);
    Editor_SpawnInit(&out);
    for( int i = 0; i < spawns->rows.line_count; i++ )
    {
        const struct Editor_SpawnRow* row = &spawns->rows.lines[i].row;
        if( spawns->rows.lines[i].kind == EDITOR_SPAWN_LINE_ROW && row->abs_x / EDITOR_SQUARE_X == map_x
            && row->abs_z / EDITOR_SQUARE_Z == map_z )
            (void)Editor_SpawnInsert(&out, row);
    }
    size = Editor_SpawnEmit(&out, NULL, 0);
    out_blob->data = ToriMem_Alloc(ToriMem_Editor(), size + 1);
    assert(out_blob->data);
    Editor_SpawnEmit(&out, out_blob->data, size + 1);
    out_blob->size = size;
    Editor_SpawnFree(&out);
    return EDITOR_HOST_OK;
}

static enum EditorHost_Status
local_doc_load(
    void* user_data,
    enum Editor_DocKind kind,
    const char* key,
    int part,
    struct EditorHost_Blob* out_blob)
{
    struct local_host* host = user_data;
    char relative[1024];
    char path[2200];
    enum EditorHost_Status status;

    assert(host);
    assert(key);
    assert(out_blob);

    out_blob->data = NULL;
    out_blob->size = 0;
    if( kind == EDITOR_DOC_TEXT && part == 0 && Editor_DocKeyValid(kind, key) && strncmp(key, "spawns:", 7) == 0 )
        return scripted_spawns_load(host, key, out_blob);
    if( !Editor_HostDocPath(host->content_dir, kind, key, part, relative, sizeof(relative)) )
        return EDITOR_HOST_REFUSED;
    snprintf(path, sizeof(path), "%s/%s", host->content_dir, relative);

    /* A record's base block is read where it is now (cfg_base_files): the
     * file a save writes may not exist yet (a world's version, a home). */
    if( kind == EDITOR_DOC_CFG && !Editor_CfgKeyOverlay(key) )
    {
        struct cfg_base base;

        if( !cfg_base_files(host->content_dir, key, &base) )
            return EDITOR_HOST_REFUSED;
        if( !base.from[0] )
            return EDITOR_HOST_ABSENT;
        snprintf(relative, sizeof(relative), "%s", base.from);
        snprintf(path, sizeof(path), "%s/%s", host->content_dir, relative);
    }

    status = read_whole_file(path, out_blob);
    if( status == EDITOR_HOST_OK && kind == EDITOR_DOC_SQUARE && part == 1 )
        return jl2_load_ids(host, relative, out_blob);
    if( status != EDITOR_HOST_OK || kind != EDITOR_DOC_CFG )
        return status;

    /* A config record is its block, not the whole all.<type> — the largest of
     * those files is several times the wire's frame bound. */
    {
        size_t start;
        size_t end;
        char* block;

        if( !cfg_block_extent(out_blob->data, out_blob->size, key, &start, &end) )
        {
            Editor_HostBlobFree(out_blob);
            return EDITOR_HOST_ABSENT;
        }
        block = ToriMem_Alloc(ToriMem_Editor(), end - start + 1);
        memcpy(block, out_blob->data + start, end - start);
        block[end - start] = '\0';
        Editor_HostBlobFree(out_blob);
        out_blob->data = block;
        out_blob->size = end - start;
    }
    return EDITOR_HOST_OK;
}

/** mkdir -p for the directories of `relative` under the content root. */
static enum EditorHost_Status
make_parents(
    const struct local_host* host,
    const char* relative)
{
    char dir[2200];
    size_t base;

    base = (size_t)snprintf(dir, sizeof(dir), "%s/", host->content_dir);
    for( const char* at = relative; *at; at++ )
    {
        if( *at != '/' )
            continue;
        snprintf(dir + base, sizeof(dir) - base, "%.*s", (int)(at - relative), relative);
        if( editor_mkdir(dir) != 0 && errno != EEXIST )
        {
            TORIRS_ERR("editor: cannot create %s: %s\n", dir, strerror(errno));
            return EDITOR_HOST_IO_ERROR;
        }
    }
    return EDITOR_HOST_OK;
}

/* An interface saves its .compack beside it. Block positions are file ids
 * while the compack is positional, and a structure edit renumbers them
 * (editor_if.h, Editor_IfCompackForSave). */
static enum EditorHost_Status
local_iface_save(
    const struct local_host* host,
    const char* path,
    const char* text,
    size_t length)
{
    struct EditorHost_Blob old_if = { NULL, 0 };
    struct EditorHost_Blob compack = { NULL, 0 };
    char compack_path[2300];
    char* rewritten = NULL;
    size_t rewritten_length = 0;
    size_t const path_length = strlen(path);
    enum EditorHost_Status status;

    assert(path_length > 3); /* Editor_HostDocPath names every IFACE "<name>.if" */
    assert(strcmp(path + path_length - 3, ".if") == 0);
    snprintf(compack_path, sizeof(compack_path), "%.*s.compack", (int)(path_length - 3), path);
    status = read_whole_file(path, &old_if);
    if( status == EDITOR_HOST_IO_ERROR )
        return status;
    status = read_whole_file(compack_path, &compack);
    if( status == EDITOR_HOST_IO_ERROR )
    {
        Editor_HostBlobFree(&old_if);
        return status;
    }
    if( !Editor_IfCompackForSave(compack.data ? compack.data : "",
            compack.size,
            old_if.data ? old_if.data : "",
            old_if.size,
            text,
            length,
            &rewritten,
            &rewritten_length) )
    {
        TORIRS_ERR("editor: %s: its components changed but the .compack is not positional; "
                   "not saved\n",
            path);
        status = EDITOR_HOST_REFUSED;
    }
    else
    {
        status = write_file_atomic(host, path, text, length);
        if( status == EDITOR_HOST_OK && rewritten )
            status = write_file_atomic(host, compack_path, rewritten, rewritten_length);
    }
    ToriMem_Free(ToriMem_Editor(), rewritten);
    Editor_HostBlobFree(&old_if);
    Editor_HostBlobFree(&compack);
    return status;
}

/*
 * A record save rewrites one block of its file and no other byte: `text` NULL
 * takes the block out. A record file it makes (Copy to new, a world's version
 * of a revision file, an import, a server overlay, a home a record is organized into)
 * joins the open revconfig's <type>.packsources in the same save; one its
 * removal leaves with nothing in it goes, and its line with it: until
 * 2026-12-14 only scripts and spawn files did, and every build after a Copy to
 * new stopped at "npc.names names record(s) no file of the world states".
 */
static enum EditorHost_Status
cfg_splice(
    struct local_host* host,
    const char* relative,
    const char* key,
    const char* text,
    size_t length)
{
    char path[2200];
    struct EditorHost_Blob file = { NULL, 0 };
    size_t start = 0;
    size_t end = 0;
    size_t total;
    size_t at = 0;
    char* merged;
    int found;
    int existed;
    int blank = 1;
    enum EditorHost_Status status;

    snprintf(path, sizeof(path), "%s/%s", host->content_dir, relative);
    existed = access(path, F_OK) == 0;
    if( text )
    {
        status = make_parents(host, relative);
        if( status != EDITOR_HOST_OK )
            return status;
    }
    status = read_whole_file(path, &file);
    if( status == EDITOR_HOST_IO_ERROR )
        return status;
    found = file.data && cfg_block_extent(file.data, file.size, key, &start, &end);
    if( !found )
    {
        start = file.size;
        end = file.size;
    }

    total = file.size - (end - start) + (text ? length : 0) + 2;
    merged = ToriMem_Alloc(ToriMem_Editor(), total);
    if( start > 0 )
        memcpy(merged, file.data, start);
    at = start;
    if( !found && text && length > 0 && file.size > 0 )
    {
        /* A new record goes at the end, after a blank separator line. */
        if( file.data[file.size - 1] != '\n' )
            merged[at++] = '\n';
        if( file.size < 2 || file.data[file.size - 2] != '\n'
            || file.data[file.size - 1] != '\n' )
            merged[at++] = '\n';
    }
    if( text && length > 0 )
    {
        memcpy(merged + at, text, length);
        at += length;
    }
    if( file.size > end )
    {
        memcpy(merged + at, file.data + end, file.size - end);
        at += file.size - end;
    }
    for( size_t i = 0; i < at && blank; i++ )
        blank = merged[i] == ' ' || merged[i] == '\t' || merged[i] == '\r' || merged[i] == '\n';
    if( blank && !text )
    {
        status = existed ? host_remove(host, path) : EDITOR_HOST_OK;
        if( status == EDITOR_HOST_OK && existed )
            list_note_file(host, relative, 0, NULL);
    }
    else if( !found && !text )
        status = EDITOR_HOST_OK;
    else
    {
        status = write_file_atomic(host, path, merged, at);
        if( status == EDITOR_HOST_OK && !existed )
            list_note_file(host, relative, 1, NULL);
    }
    ToriMem_Free(ToriMem_Editor(), merged);
    Editor_HostBlobFree(&file);
    return status;
}

/*
 * The home a record organized out of the revision's dump moved to joins every
 * OTHER revconfig's list that names that dump, in its sorted place: those
 * worlds build the revision's records through the dump, and without the line
 * they would lose this one (the same rule `cachepack organize` follows: every
 * world naming the revision's files gets its new files). A move of a record,
 * not an edit of theirs: what they build is unchanged.
 */
static void
list_follow_organize(
    const struct local_host* host,
    const char* dump,
    const char* home)
{
    const char* list = Editor_HostListFor(home);
    const char* open = Editor_AllocPackRevconfig();
    char tree_rev[128] = "";
    char path[1500];
    DIR* dir;
    struct dirent* entry;

    if( !list )
        return;
    if( open && open[0] )
        snprintf(tree_rev, sizeof(tree_rev), "%s", Editor_AllocPackRevconfigLabel());
    else
        (void)RSCache_TreeRev(host->content_dir, tree_rev, sizeof(tree_rev));
    snprintf(path, sizeof(path), "%s/pack", host->content_dir);
    dir = opendir(path);
    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        char list_path[1800];
        struct EditorHost_Blob blob = { NULL, 0 };
        char* edited = NULL;
        size_t edited_length = 0;
        int names_dump = 0;

        if( entry->d_name[0] == '.' || strcmp(entry->d_name, tree_rev) == 0 )
            continue;
        snprintf(list_path, sizeof(list_path), "%s/pack/%s/%s", host->content_dir, entry->d_name, list);
        if( read_whole_file(list_path, &blob) != EDITOR_HOST_OK )
            continue;
        for( size_t at = 0; at < blob.size && !names_dump; )
        {
            size_t end;
            size_t next;

            if( list_line(blob.data, blob.size, at, &end, &next) && list_cmp(blob.data, at, end, dump) == 0 )
                names_dump = 1;
            at = next;
        }
        if( names_dump && Editor_HostListTextEdit(blob.data, blob.size, home, NULL, NULL,
                strcmp(list, "spawn.packsources") == 0, &edited, &edited_length) )
        {
            if( write_file_atomic(host, list_path, edited, edited_length) == EDITOR_HOST_OK )
                TORIRS_LOG("editor: pack/%s/%s names %s too (it names the dump the record left)\n", entry->d_name, list,
                    home);
            ToriMem_Free(ToriMem_Editor(), edited);
        }
        Editor_HostBlobFree(&blob);
    }
    closedir(dir);
}

/*
 * A record's base block (cfg_base_files): saved where the lists put it. A
 * record of the revision's dump is ORGANIZED by its save: its whole block
 * (the dump's, every field stated, with the edit) goes to its home and leaves
 * the dump, so the record is stated once. A world's first edit of a record
 * of a revision home file makes the world's version of that file, whole
 * (its list names it in place of the revision's file, under a version note;
 * the revision's file is never written).
 */
static enum EditorHost_Status
cfg_base_save(
    struct local_host* host,
    const char* key,
    const char* text,
    size_t length)
{
    struct cfg_base base;
    enum EditorHost_Status status;

    if( !cfg_base_files(host->content_dir, key, &base) )
        return EDITOR_HOST_REFUSED;
    if( !text && base.organize )
        return cfg_splice(host, base.from, key, NULL, 0);
    if( base.whole_copy && base.append )
    {
        struct EditorHost_Blob own = { NULL, 0 };
        struct EditorHost_Blob other = { NULL, 0 };
        char path[2200];
        char from[2200];
        char* joined;
        size_t at;

        if( !text )
            return EDITOR_HOST_OK;
        /* The world's list names its own file at the version's path and the
         * other file too: the other's blocks join the world's file, whose
         * line stays, and the other's line goes. */
        snprintf(path, sizeof(path), "%s/%s", host->content_dir, base.write);
        snprintf(from, sizeof(from), "%s/%s", host->content_dir, base.from);
        status = read_whole_file(path, &own);
        if( status == EDITOR_HOST_OK )
            status = read_whole_file(from, &other);
        if( status != EDITOR_HOST_OK )
        {
            Editor_HostBlobFree(&own);
            Editor_HostBlobFree(&other);
            return status == EDITOR_HOST_ABSENT ? EDITOR_HOST_IO_ERROR : status;
        }
        joined = ToriMem_Alloc(ToriMem_Editor(), own.size + other.size + 2);
        assert(joined);
        memcpy(joined, own.data, own.size);
        at = own.size;
        if( at > 0 && joined[at - 1] != '\n' )
            joined[at++] = '\n';
        memcpy(joined + at, other.data, other.size);
        at += other.size;
        status = write_file_atomic(host, path, joined, at);
        ToriMem_Free(ToriMem_Editor(), joined);
        Editor_HostBlobFree(&own);
        Editor_HostBlobFree(&other);
        if( status != EDITOR_HOST_OK )
            return status;
        list_drop_line(host, base.from);
        TORIRS_LOG("editor: %s's blocks joined %s, %s's own file at that path (the list no longer names %s)\n",
            base.from, base.write, Editor_RecordsWorld(), base.from);
    }
    else if( base.whole_copy )
    {
        char path[2200];

        snprintf(path, sizeof(path), "%s/%s", host->content_dir, base.write);
        if( access(path, F_OK) != 0 )
        {
            struct EditorHost_Blob whole = { NULL, 0 };
            char from[2200];

            if( !text )
                return EDITOR_HOST_OK;
            snprintf(from, sizeof(from), "%s/%s", host->content_dir, base.from);
            status = read_whole_file(from, &whole);
            if( status != EDITOR_HOST_OK )
                return status == EDITOR_HOST_ABSENT ? EDITOR_HOST_IO_ERROR : status;
            status = make_parents(host, base.write);
            if( status == EDITOR_HOST_OK )
                status = write_file_atomic(host, path, whole.data, whole.size);
            Editor_HostBlobFree(&whole);
            if( status != EDITOR_HOST_OK )
                return status;
            list_note_file(host, base.write, 1, base.from);
            TORIRS_LOG("editor: %s is %s's own file for %s, which is in another world's place (its list line takes "
                       "that file's; the other world's file and lists are unchanged)\n",
                base.write, Editor_RecordsWorld(), base.from);
        }
    }
    status = cfg_splice(host, base.write, key, text, length);
    if( status == EDITOR_HOST_OK && base.organize )
    {
        status = cfg_splice(host, base.from, key, NULL, 0);
        if( status == EDITOR_HOST_OK )
        {
            list_follow_organize(host, base.from, base.write);
            TORIRS_LOG("editor: %s organized: its block moved from %s to %s\n", key, base.from, base.write);
        }
    }
    return status;
}

/* ---- a world's own asset file and its pack line --------------------------- */

/*
 * An asset document (an interface, a clientscript) is saved where the world's
 * pack line says its bytes are (Editor_DocTreeAssetPath). A file in another
 * world's place is never written: the world gets its own file in its own
 * place (Editor_WorldFileNew), made from that file, and in the same save its
 * line in pack/<world>/<stem>.pack names it -- `file("<path under the kind
 * folder>")`, the group keeping its id and name -- with the note
 * `// version of <the file() it named before>` above (editor_worldfile.h).
 * Removing that file gives the line its old file() back (the note's); a line
 * with no note is the world's own group, and goes with its file. A group the
 * world's pack has no line for gets one, after the highest id. Nothing else of
 * the pack file changes, and no other world's pack is read or written.
 */

/* The line of group `name` in `text` (`<id> = <name> ...`): its start and end
 * (newline excluded), the start of the note line above it ((size_t)-1: none),
 * and the highest id of any line. 0 when no line names it. */
static int
pack_line_find(
    const char* text,
    size_t size,
    const char* name,
    size_t* out_start,
    size_t* out_end,
    size_t* out_note,
    long* out_max_id)
{
    size_t const name_length = strlen(name);
    size_t at = 0;
    size_t previous = (size_t)-1;
    int found = 0;

    *out_max_id = -1;
    *out_note = (size_t)-1;
    while( at < size )
    {
        const char* newline = memchr(text + at, '\n', size - at);
        size_t const end = newline ? (size_t)(newline - text) : size;
        size_t content = end;
        size_t i = at;

        if( content > at && text[content - 1] == '\r' )
            content--;
        if( i < content && text[i] >= '0' && text[i] <= '9' )
        {
            long const id = strtol(text + i, NULL, 10);

            while( i < content && text[i] >= '0' && text[i] <= '9' )
                i++;
            while( i < content && (text[i] == ' ' || text[i] == '\t') )
                i++;
            if( id > *out_max_id )
                *out_max_id = id;
            if( i < content && text[i] == '=' )
            {
                i++;
                while( i < content && (text[i] == ' ' || text[i] == '\t') )
                    i++;
                if( !found && content - i >= name_length && memcmp(text + i, name, name_length) == 0
                    && (i + name_length == content || text[i + name_length] == ' ' || text[i + name_length] == '\t') )
                {
                    char of[EDITOR_RECORDS_PATH_MAX];
                    char hash[40];

                    found = 1;
                    *out_start = at;
                    *out_end = content;
                    if( previous != (size_t)-1
                        && Editor_WorldFileNoteParse(text + previous, at - 1 - previous, of, sizeof(of), hash,
                            sizeof(hash)) )
                        *out_note = previous;
                }
            }
        }
        previous = at;
        at = newline ? end + 1 : size;
    }
    return found;
}

/* The file() value of the line [start, end), else the group's name (a line
 * with no file() is read at its name, cp_asset_file). */
static void
pack_line_file(
    const char* line,
    size_t length,
    const char* name,
    char* out,
    size_t out_size)
{
    const char* at = NULL;
    const char* close;

    for( size_t i = 0; i + 6 <= length; i++ )
        if( memcmp(line + i, "file(\"", 6) == 0 )
            at = line + i + 6;
    close = at ? memchr(at, '"', length - (size_t)(at - line)) : NULL;
    if( close )
        snprintf(out, out_size, "%.*s", (int)(close - at), at);
    else
        snprintf(out, out_size, "%s", name);
}

/* `line` (no newline) with its file() set to `file`: hashname()/hashcode()
 * and everything before file() are kept. */
static int
pack_line_with_file(
    const char* line,
    size_t length,
    const char* file,
    char* out,
    size_t out_size)
{
    size_t keep = length;
    int written;

    for( size_t i = 0; i + 7 <= length; i++ )
        if( memcmp(line + i, " file(\"", 7) == 0 )
        {
            keep = i;
            break;
        }
    while( keep > 0 && (line[keep - 1] == ' ' || line[keep - 1] == '\t') )
        keep--;
    written = snprintf(out, out_size, "%.*s file(\"%s\")", (int)keep, line, file);
    return written > 0 && (size_t)written < out_size;
}

/* Replace [start, end) of `blob` with `with` (`with_length` bytes) and write
 * the result to `path`. */
static enum EditorHost_Status
pack_write_spliced(
    struct local_host* host,
    const char* path,
    const struct EditorHost_Blob* blob,
    size_t start,
    size_t end,
    const char* with,
    size_t with_length)
{
    size_t const total = blob->size - (end - start) + with_length;
    char* out = ToriMem_Alloc(ToriMem_Editor(), total + 1);
    enum EditorHost_Status status;

    assert(out);
    memcpy(out, blob->data, start);
    memcpy(out + start, with, with_length);
    memcpy(out + start + with_length, blob->data + end, blob->size - end);
    status = write_file_atomic(host, path, out, total);
    ToriMem_Free(ToriMem_Editor(), out);
    return status;
}

/* Set `world`'s line of group `name` in pack/<world>/<stem>.pack to name
 * `file`; `of` (or NULL) is the file() it named before, kept in the note. */
static enum EditorHost_Status
pack_line_set(
    struct local_host* host,
    const char* world,
    const char* stem,
    const char* name,
    const char* file,
    const char* of)
{
    char path[1600];
    char line[1400];
    char note[EDITOR_RECORDS_PATH_MAX + 64] = "";
    char with[2900];
    struct EditorHost_Blob blob;
    size_t start = 0;
    size_t end = 0;
    size_t note_at;
    long max_id;
    int length;
    enum EditorHost_Status status;

    snprintf(path, sizeof(path), "%s/pack/%s/%s.pack", host->content_dir, world, stem);
    status = read_whole_file(path, &blob);
    if( status != EDITOR_HOST_OK )
    {
        TORIRS_ERR("editor: %s does not read: %s's line for %s is not written\n", path, world, name);
        return EDITOR_HOST_REFUSED;
    }
    if( of && of[0] )
        (void)Editor_WorldFileNote(of, NULL, note, sizeof(note));
    if( !pack_line_find(blob.data, blob.size, name, &start, &end, &note_at, &max_id) )
    {
        /* A group the world adds: after the highest id, at the end. */
        int const nl = blob.size > 0 && blob.data[blob.size - 1] != '\n';

        length = snprintf(with, sizeof(with), "%s%ld = %s file(\"%s\")\n", nl ? "\n" : "", max_id + 1, name, file);
        assert(length > 0 && (size_t)length < sizeof(with));
        status = pack_write_spliced(host, path, &blob, blob.size, blob.size, with, (size_t)length);
    }
    else
    {
        if( !pack_line_with_file(blob.data + start, end - start, file, line, sizeof(line)) )
            status = EDITOR_HOST_REFUSED;
        else
        {
            /* A note already above stays: it names the file the world's line
             * named first. */
            if( end - start == strlen(line) && memcmp(blob.data + start, line, end - start) == 0 )
            {
                /* The line names it already. */
                Editor_HostBlobFree(&blob);
                return EDITOR_HOST_OK;
            }
            if( note_at != (size_t)-1 || !note[0] )
                length = snprintf(with, sizeof(with), "%s", line);
            else
                length = snprintf(with, sizeof(with), "%s\n%s", note, line);
            assert(length > 0 && (size_t)length < sizeof(with));
            status = pack_write_spliced(host, path, &blob, start, end, with, (size_t)length);
        }
    }
    if( status == EDITOR_HOST_OK )
        TORIRS_LOG("editor: pack/%s/%s.pack: %s is file(\"%s\")%s%s\n", world, stem, name, file,
            note[0] ? ", made from " : "", note[0] ? of : "");
    Editor_HostBlobFree(&blob);
    return status;
}

/* The world's file `file` of group `name` is gone: its line takes back the
 * file() its note names, or, with no note, goes (a group the world added). */
static void
pack_line_drop(
    struct local_host* host,
    const char* world,
    const char* stem,
    const char* name,
    const char* file)
{
    char path[1600];
    char stated[EDITOR_RECORDS_PATH_MAX];
    char of[EDITOR_RECORDS_PATH_MAX];
    char hash[40];
    char line[1400];
    struct EditorHost_Blob blob;
    size_t start = 0;
    size_t end = 0;
    size_t note_at;
    long max_id;

    snprintf(path, sizeof(path), "%s/pack/%s/%s.pack", host->content_dir, world, stem);
    if( read_whole_file(path, &blob) != EDITOR_HOST_OK )
        return;
    if( pack_line_find(blob.data, blob.size, name, &start, &end, &note_at, &max_id) )
    {
        pack_line_file(blob.data + start, end - start, name, stated, sizeof(stated));
        if( strcmp(stated, file) != 0 )
            ; /* the line names another file: not this removal's */
        else if( note_at != (size_t)-1
                 && Editor_WorldFileNoteParse(blob.data + note_at, start - 1 - note_at, of, sizeof(of), hash,
                     sizeof(hash))
                 && pack_line_with_file(blob.data + start, end - start, of, line, sizeof(line)) )
        {
            if( pack_write_spliced(host, path, &blob, note_at, end, line, strlen(line)) == EDITOR_HOST_OK )
                TORIRS_LOG("editor: pack/%s/%s.pack: %s is file(\"%s\") again\n", world, stem, name, of);
        }
        else
        {
            size_t const cut_end = end < blob.size ? end + 1 : end;

            if( pack_write_spliced(host, path, &blob, note_at != (size_t)-1 ? note_at : start, cut_end, "", 0)
                == EDITOR_HOST_OK )
                TORIRS_LOG("editor: pack/%s/%s.pack: %s's line goes with its file\n", world, stem, name);
        }
    }
    Editor_HostBlobFree(&blob);
}

/* An asset document's kind folder and extension ("interfaces", "if"), its
 * group's name, or 0 for a document that is no asset. */
static int
asset_doc(
    enum Editor_DocKind kind,
    const char* key,
    const char** out_dir,
    const char** out_ext,
    const char** out_name)
{
    if( kind == EDITOR_DOC_IFACE )
    {
        *out_dir = "interfaces";
        *out_ext = "if";
        *out_name = key + 3;
        return 1;
    }
    if( kind == EDITOR_DOC_TEXT && strncmp(key, "cs2:", 4) == 0 )
    {
        *out_dir = "scripts";
        *out_ext = "cs2";
        *out_name = key + 4;
        return 1;
    }
    return 0;
}

/* `rel` (`<dir>/<file>.<ext>`) as its pack line's file() value, `<file>`. */
static int
asset_file_value(
    const char* rel,
    const char* dir,
    const char* ext,
    char* out,
    size_t out_size)
{
    size_t const dir_length = strlen(dir);
    size_t const ext_length = strlen(ext);
    size_t const length = strlen(rel);
    int written;

    if( strncmp(rel, dir, dir_length) != 0 || rel[dir_length] != '/' || length < dir_length + ext_length + 3
        || rel[length - ext_length - 1] != '.' || strcmp(rel + length - ext_length, ext) != 0 )
        return 0;
    written = snprintf(out, out_size, "%.*s", (int)(length - ext_length - 1 - dir_length - 1), rel + dir_length + 1);
    return written > 0 && (size_t)written < out_size;
}

/* Copy the file `from` to `to` (both under the content root), when `from`
 * exists. */
static enum EditorHost_Status
asset_copy(
    struct local_host* host,
    const char* from,
    const char* to)
{
    char path[2200];
    struct EditorHost_Blob blob;
    enum EditorHost_Status status;

    snprintf(path, sizeof(path), "%s/%s", host->content_dir, from);
    status = read_whole_file(path, &blob);
    if( status == EDITOR_HOST_ABSENT )
        return EDITOR_HOST_OK;
    if( status != EDITOR_HOST_OK )
        return status;
    snprintf(path, sizeof(path), "%s/%s", host->content_dir, to);
    status = write_file_atomic(host, path, blob.data, blob.size);
    Editor_HostBlobFree(&blob);
    return status;
}

/*
 * Before an asset document's save: on a world, the file the save writes is
 * the world's own (in `rel`, rewritten when the world gets a new file), and
 * the world's pack line names it. OK with nothing to do off a world or for a
 * document that is no asset.
 */
static enum EditorHost_Status
asset_to_world(
    struct local_host* host,
    enum Editor_DocKind kind,
    const char* key,
    char* rel,
    size_t rel_size)
{
    const char* world = Editor_AllocActiveWorld();
    const char* dir;
    const char* ext;
    const char* name;
    const char* stem;
    char of[EDITOR_RECORDS_PATH_MAX];
    char file[EDITOR_RECORDS_PATH_MAX];
    char made[1024];
    enum EditorHost_Status status;

    if( !world || !world[0] || !asset_doc(kind, key, &dir, &ext, &name) )
        return EDITOR_HOST_OK;
    stem = Editor_DocTreeAssetPack(dir);
    assert(stem);
    if( !asset_file_value(rel, dir, ext, of, sizeof(of)) )
        return EDITOR_HOST_REFUSED;
    if( Editor_WorldFileInPlace(rel, world) )
    {
        /* The world's own file: edited in place; its line names it already,
         * unless the group is new (no line yet). */
        return pack_line_set(host, world, stem, name, of, NULL);
    }
    made[0] = '\0';
    for( int attempt = 0; attempt < 100; attempt++ )
    {
        char path[2200];

        if( !Editor_WorldFileNew(world, rel, attempt, made, sizeof(made)) )
            return EDITOR_HOST_REFUSED;
        snprintf(path, sizeof(path), "%s/%s", host->content_dir, made);
        if( access(path, F_OK) != 0 )
            break;
        made[0] = '\0';
    }
    if( !made[0] || !asset_file_value(made, dir, ext, file, sizeof(file)) )
        return EDITOR_HOST_REFUSED;
    status = make_parents(host, made);
    if( status != EDITOR_HOST_OK )
        return status;
    /* The world's file is made from the one its line named (an interface's
     * .compack beside it too), then the save writes it. */
    status = asset_copy(host, rel, made);
    if( status == EDITOR_HOST_OK && kind == EDITOR_DOC_IFACE )
    {
        char from[1100];
        char to[1100];

        snprintf(from, sizeof(from), "%.*s.compack", (int)(strlen(rel) - 3), rel);
        snprintf(to, sizeof(to), "%.*s.compack", (int)(strlen(made) - 3), made);
        status = asset_copy(host, from, to);
    }
    if( status == EDITOR_HOST_OK )
        status = pack_line_set(host, world, stem, name, file, of);
    if( status == EDITOR_HOST_OK )
    {
        TORIRS_LOG("editor: %s is %s's own now: %s (made from %s)\n", name, world, made, rel);
        snprintf(rel, rel_size, "%s", made);
    }
    return status;
}

/* 1 when `rel`, an asset document's file, is another world's on a world:
 * a delete there removes no file, only the world's line. */
static int
asset_elsewhere(
    enum Editor_DocKind kind,
    const char* key,
    const char* rel)
{
    const char* world = Editor_AllocActiveWorld();
    const char* dir;
    const char* ext;
    const char* name;

    return world && world[0] && asset_doc(kind, key, &dir, &ext, &name) && !Editor_WorldFileInPlace(rel, world);
}

/* After an asset document's delete (its file removed when it was the
 * world's own): the world's line follows. */
static void
asset_removed(
    struct local_host* host,
    enum Editor_DocKind kind,
    const char* key,
    const char* rel)
{
    const char* world = Editor_AllocActiveWorld();
    const char* dir;
    const char* ext;
    const char* name;
    char file[EDITOR_RECORDS_PATH_MAX];

    if( !world || !world[0] || !asset_doc(kind, key, &dir, &ext, &name)
        || !asset_file_value(rel, dir, ext, file, sizeof(file)) )
        return;
    if( kind == EDITOR_DOC_IFACE && Editor_WorldFileInPlace(rel, world) )
    {
        char compack[2300];

        snprintf(compack, sizeof(compack), "%s/%.*s.compack", host->content_dir, (int)(strlen(rel) - 3), rel);
        (void)host_remove(host, compack);
    }
    pack_line_drop(host, world, Editor_DocTreeAssetPack(dir), name, file);
}

static enum EditorHost_Status
local_doc_save(
    void* user_data,
    enum Editor_DocKind kind,
    const char* key,
    int part,
    const char* text,
    size_t length)
{
    struct local_host* host = user_data;
    char relative[1024];
    char path[2200];
    enum EditorHost_Status status;

    assert(host);
    assert(key);
    assert(text || length == 0);

    g_host_saved_count = 0;
    if( host->lock_path[0] == '\0' )
    {
        TORIRS_ERR("editor: refusing to save without the session lock\n");
        return EDITOR_HOST_LOCKED;
    }
    if( !Editor_HostDocPath(host->content_dir, kind, key, part, relative, sizeof(relative)) )
        return EDITOR_HOST_REFUSED;
    if( kind == EDITOR_DOC_CFG && !Editor_CfgKeyOverlay(key) )
        return cfg_base_save(host, key, text, length);
    if( kind == EDITOR_DOC_CFG )
        return cfg_splice(host, relative, key, text, length);
    snprintf(path, sizeof(path), "%s/%s", host->content_dir, relative);

    /* A delete makes no directories. A script or spawn file made or removed
     * here joins or leaves the open revconfig's list in the same save. */
    if( !text )
    {
        int const existed = access(path, F_OK) == 0;

        if( asset_elsewhere(kind, key, relative) )
        {
            /* Another world's file is never removed: the world drops its
             * line of the group. */
            asset_removed(host, kind, key, relative);
            return EDITOR_HOST_OK;
        }
        status = host_remove(host, path);
        if( status == EDITOR_HOST_OK && existed )
        {
            list_note_file(host, relative, 0, NULL);
            asset_removed(host, kind, key, relative);
        }
        return status;
    }
    /* An asset on a world: the world's own file, its pack line naming it. */
    status = asset_to_world(host, kind, key, relative, sizeof(relative));
    if( status != EDITOR_HOST_OK )
        return status;
    snprintf(path, sizeof(path), "%s/%s", host->content_dir, relative);
    status = make_parents(host, relative);
    if( status != EDITOR_HOST_OK )
        return status;

    if( kind == EDITOR_DOC_IFACE )
        return local_iface_save(host, path, text, length);
    if( kind == EDITOR_DOC_SQUARE && part == 1 )
        return jl2_save_named(host, relative, path, text, length);
    {
        int const existed = access(path, F_OK) == 0;

        status = write_file_atomic(host, path, text, length);
        if( status == EDITOR_HOST_OK && !existed )
            list_note_file(host, relative, 1, NULL);
        return status;
    }
}

static const struct EditorHost_VTable local_vtable = {
    local_square_list, local_square_load, local_square_save, local_spawn_save,
    local_session,     local_free,        local_doc_load,    local_doc_save,
};

int
Editor_HostOpenLocal(
    struct EditorHost* host,
    const char* content_dir,
    const char* repo_root)
{
    struct local_host* local;

    assert(host);
    assert(content_dir);

    local = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*local));

    snprintf(local->content_dir, sizeof(local->content_dir), "%s", content_dir);
    if( repo_root )
        snprintf(local->repo_root, sizeof(local->repo_root), "%s", repo_root);

    host->vtable = &local_vtable;
    host->user_data = local;
    /* The tree's revision, for Editor_HostServerRoot asked without a tree. */
    {
        char rev[EDITOR_HOST_SERVER_ROOT_MAX];
        (void)Editor_HostTreeRevision(content_dir, rev, sizeof(rev));
        snprintf(g_local_tree_rev, sizeof(g_local_tree_rev), "%s", rev);
    }
    /* The scripted spawns' walk starts now, so the first square open (the
     * world's, seconds from now) finds its snapshot landed or nearly so. */
    scripted_spawns_start(local);
    return 1;
}

const char*
Editor_HostLocalLockHolder(const struct EditorHost* host)
{
    assert(host);
    assert(host->vtable == &local_vtable);
    return ((const struct local_host*)host->user_data)->lock_holder;
}

enum EditorHost_Status
Editor_HostLocalWriteFile(
    struct EditorHost* host,
    const char* relative,
    const void* data,
    size_t length)
{
    struct local_host* local;
    char path[2300];
    enum EditorHost_Status status;

    assert(host);
    assert(host->vtable == &local_vtable);
    assert(relative);
    assert(relative[0] && relative[0] != '/');
    assert(data || length == 0);
    local = host->user_data;
    if( local->lock_path[0] == '\0' )
    {
        TORIRS_ERR("editor: refusing to write %s without the session lock\n", relative);
        return EDITOR_HOST_LOCKED;
    }
    status = make_parents(local, relative);
    if( status != EDITOR_HOST_OK )
        return status;
    snprintf(path, sizeof(path), "%s/%s", local->content_dir, relative);
    return write_file_atomic(local, path, data, length);
}

void
Editor_HostLocalListNote(
    struct EditorHost* host,
    const char* relative,
    int present)
{
    assert(host);
    assert(host->vtable == &local_vtable);
    assert(relative);
    list_note_file(host->user_data, relative, present, NULL);
}

void
Editor_HostLocalVersionOf(
    struct EditorHost* host,
    const char* relative,
    const char* of)
{
    struct local_host* local;

    assert(host);
    assert(host->vtable == &local_vtable);
    assert(relative);
    assert(relative[0]);
    assert(of);
    assert(of[0]);
    local = host->user_data;
    for( int i = 0; i < local->version_count; i++ )
        if( strcmp(local->versions[i].rel, relative) == 0 )
        {
            snprintf(local->versions[i].of, sizeof(local->versions[i].of), "%s", of);
            return;
        }
    /* A plan that never reached its save leaves room for the next. */
    if( local->version_count == (int)(sizeof(local->versions) / sizeof(local->versions[0])) )
    {
        memmove(&local->versions[0], &local->versions[1], sizeof(local->versions) - sizeof(local->versions[0]));
        local->version_count--;
    }
    snprintf(local->versions[local->version_count].rel, sizeof(local->versions[0].rel), "%s", relative);
    snprintf(local->versions[local->version_count].of, sizeof(local->versions[0].of), "%s", of);
    local->version_count++;
}

/* ---- open in the user's editor ---------------------------------------------- */

/** The user's own template (Triggers > External editor; editor_prefs.ini),
 *  "" for the built-in default. TORIRS_EDITOR_OPEN_CMD wins over it. */
static char g_open_template[512];

/* Launches held for an agent session (editor_host.h, Editor_HostLocalHoldLaunches). */
static int g_launch_hold;
static int g_launch_armed;

void
Editor_HostLocalHoldLaunches(void)
{
    g_launch_hold = 1;
}

void
Editor_HostLocalArmLaunches(void)
{
    g_launch_armed = 1;
}

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
EM_JS(int, local_page_focused, (void), { return (typeof document !== 'undefined' && document.hasFocus()) ? 1 : 0; });
#endif

int
Editor_HostLocalWindowFocused(void)
{
#if defined(_WIN32)
    /* The foreground window is one of this process's (the editor's own, or
     * a popped-out panel): the owner is back from their text editor. */
    HWND const foreground = GetForegroundWindow();
    DWORD pid = 0;
    if( !foreground )
        return 0;
    (void)GetWindowThreadProcessId(foreground, &pid);
    return pid == GetCurrentProcessId() ? 1 : 0;
#elif defined(__EMSCRIPTEN__)
    return local_page_focused();
#else
    /* SDL's focus is the platform layer's; Linux's watcher (inotify) needs no
     * nudge. Unknown: no revalidation on focus. */
    return -1;
#endif
}

int
Editor_HostLocalLaunchHeld(char kind)
{
    const char* no_editor = getenv("TORIRS_MAPED_NO_EXTERNAL_EDITOR");
    const char* own = NULL;

    assert(kind == 'e' || kind == 'r' || kind == 'd');
    if( !g_launch_hold && !(no_editor && no_editor[0] == '1') )
        return 0;
    if( kind == 'e' )
        return !g_launch_armed;
    own = getenv(kind == 'r' ? "TORIRS_EDITOR_REVEAL_CMD" : "TORIRS_EDITOR_DIFF_CMD");
    return !(own && own[0]);
}

#if !defined(__EMSCRIPTEN__)
/* A held launch: what it would have run, in the client's log. */
static void
local_say_held(
    char kind,
    const char* command)
{
    TORIRS_ERR("editor: not started (an agent session: %s): %s\n",
        kind == 'e' ? "arm a command with the agent's external_editor verb"
                    : kind == 'r' ? "set TORIRS_EDITOR_REVEAL_CMD to start a file manager"
                                  : "set TORIRS_EDITOR_DIFF_CMD to start a diff tool",
        command);
}
#endif

void
Editor_HostLocalSetOpenTemplate(const char* tmpl)
{
    snprintf(g_open_template, sizeof(g_open_template), "%s", tmpl ? tmpl : "");
}

char
Editor_HostLocalOpenTemplateSource(
    char* out,
    size_t out_size)
{
    const char* env = getenv("TORIRS_EDITOR_OPEN_CMD");
    char source = 'd';
    const char* tmpl = "";

    if( env && env[0] )
    {
        source = 'e';
        tmpl = env;
    }
    else if( g_open_template[0] )
    {
        source = 'p';
        tmpl = g_open_template;
    }
    if( out && out_size > 0 )
        snprintf(out, out_size, "%s", tmpl);
    return source;
}

#if defined(__EMSCRIPTEN__)

#include <emscripten.h>

enum EditorHost_Status
Editor_HostLocalOpenInEditor(
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size)
{
    assert(path);
    (void)line;
    if( out_cmdline && out_size > 0 )
        out_cmdline[0] = '\0';
    return EDITOR_HOST_UNSUPPORTED;
}

enum EditorHost_Status
Editor_HostLocalOpenFolderInEditor(
    const char* folder,
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size)
{
    (void)folder;
    return Editor_HostLocalOpenInEditor(path, line, out_cmdline, out_size);
}

/* The page's Script panel (web/index.html window.torirsScriptOpenAt): 1 when
 * the page has one, which it has on an editor boot that reached the daemon. */
EM_JS(int, editor_web_script_open_at, (const char* path, int line, int col), {
    if( typeof window === 'undefined' || typeof window.torirsScriptOpenAt !== 'function' )
        return 0;
    return window.torirsScriptOpenAt(UTF8ToString(path), line, col) ? 1 : 0;
});

/* A browser tab starts no program: an editor link opens the file in the
 * page's Script panel instead, on the editor server's own document (design
 * "Editing rs2 in the browser": every editor link opens there, at the line).
 * `path` is content-relative here ("server/scripts/..."): the panel names the
 * document by it. */
enum EditorHost_Status
Editor_HostLocalOpenAt(
    const char* folder,
    const char* path,
    int line,
    int col,
    int dry_run,
    char* out_cmdline,
    size_t out_size)
{
    (void)folder;
    assert(path);
    if( out_cmdline && out_size > 0 )
        snprintf(out_cmdline, out_size, "script panel: %s:%d:%d", path, line, col);
    if( dry_run )
        return EDITOR_HOST_OK;
    return editor_web_script_open_at(path, line, col) ? EDITOR_HOST_OK : EDITOR_HOST_UNSUPPORTED;
}

const char*
Editor_HostLocalEditorWho(int folder)
{
    (void)folder;
    return "the page's Script panel: a browser tab starts no program";
}

int
Editor_HostLocalEditorFound(void)
{
    return 0;
}

/* A browser tab has no file manager to hand a path to. */
enum EditorHost_Status
Editor_HostLocalRevealInFileManager(
    const char* path,
    char* out_cmdline,
    size_t out_size)
{
    assert(path);
    if( out_cmdline && out_size > 0 )
        out_cmdline[0] = '\0';
    return EDITOR_HOST_UNSUPPORTED;
}

#elif defined(_WIN32)

/** VS Code's launcher on PATH is code.cmd. */
static int
local_have_code(void)
{
    char found[MAX_PATH];
    return SearchPathA(NULL, "code.cmd", NULL, sizeof(found), found, NULL) != 0;
}

/** The template Open in editor runs: the user's own (a folder's own first,
 *  when a folder is opened), else the default for what this machine has. */
static const char*
local_open_template(
    int folder,
    int* out_from_env)
{
    const char* tmpl = folder ? getenv("TORIRS_EDITOR_OPEN_FOLDER_CMD") : NULL;

    if( !tmpl || !tmpl[0] )
        tmpl = getenv("TORIRS_EDITOR_OPEN_CMD");
    *out_from_env = tmpl && tmpl[0];
    if( *out_from_env )
        return tmpl;
    /* The user's chosen editor counts as found: it is theirs to start. */
    if( g_open_template[0] )
        return *out_from_env = 1, g_open_template;
    return folder ? Editor_OpenFolderCommandDefault(local_have_code(), 'w')
                  : Editor_OpenCommandDefaultWindows(local_have_code());
}

const char*
Editor_HostLocalEditorWho(int folder)
{
    int from_env;

    (void)local_open_template(folder, &from_env);
    if( Editor_HostLocalOpenTemplateSource(NULL, 0) == 'p' )
        return "your external editor command";
    if( folder && !from_env && !local_have_code() )
        return "Explorer";
    return Editor_OpenCommandWho(from_env, local_have_code(), 'w');
}

int
Editor_HostLocalEditorFound(void)
{
    int from_env;

    (void)local_open_template(0, &from_env);
    return from_env || local_have_code();
}

enum EditorHost_Status
Editor_HostLocalOpenFolderInEditor(
    const char* folder,
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size)
{
    return Editor_HostLocalOpenAt(folder, path, line, 1, 0, out_cmdline, out_size);
}

enum EditorHost_Status
Editor_HostLocalOpenAt(
    const char* folder,
    const char* path,
    int line,
    int col,
    int dry_run,
    char* out_cmdline,
    size_t out_size)
{
    int from_env;
    const char* tmpl;
    char command[2048];
    char cmd_line[2200];
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;

    assert(path);
    if( out_cmdline && out_size > 0 )
        out_cmdline[0] = '\0';
    tmpl = local_open_template(folder != NULL, &from_env);
    if( Editor_OpenCommandLineAt(tmpl, folder, path, line, col, command, sizeof(command)) == 0 )
        return EDITOR_HOST_REFUSED;
    if( out_cmdline && out_size > 0 )
        snprintf(out_cmdline, out_size, "%s", command);
    if( dry_run )
        return EDITOR_HOST_OK;
    if( Editor_HostLocalLaunchHeld('e') )
        return local_say_held('e', command), EDITOR_HOST_OK;
    /* Through cmd.exe, as the user's own command line (start, a .cmd), with
     * no console and not waited on: the editor is never this process's. */
    snprintf(cmd_line, sizeof(cmd_line), "cmd.exe /d /c %s", command);
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    memset(&process, 0, sizeof(process));
    if( !CreateProcessA(NULL, cmd_line, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, NULL, &startup,
            &process) )
        return EDITOR_HOST_IO_ERROR;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return EDITOR_HOST_OK;
}

enum EditorHost_Status
Editor_HostLocalOpenInEditor(
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size)
{
    return Editor_HostLocalOpenFolderInEditor(NULL, path, line, out_cmdline, out_size);
}

/* Explorer. A file on disk is selected in its folder (`/select,`); a folder
 * is opened; a path that is not on disk yet shows its nearest folder that
 * is, opened -- the place the file will appear. REFUSED when the path does
 * not fit or nothing of it exists (a drive that is not there). */
enum EditorHost_Status
Editor_HostLocalRevealInFileManager(
    const char* path,
    char* out_cmdline,
    size_t out_size)
{
    const char* tmpl = getenv("TORIRS_EDITOR_REVEAL_CMD");
    char full[1024];
    char command[2048];
    char cmd_line[2200];
    DWORD length;
    DWORD attributes;
    int is_folder;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;

    assert(path);
    if( out_cmdline && out_size > 0 )
        out_cmdline[0] = '\0';
    /* `/select,` reads backslashes only and nothing relative to this
     * process: GetFullPathName gives both (it spells the path, it does not
     * ask the disk for it). */
    length = GetFullPathNameA(path, (DWORD)sizeof(full), full, NULL);
    if( length == 0 || length >= sizeof(full) )
        return EDITOR_HOST_REFUSED;
    attributes = GetFileAttributesA(full);
    while( attributes == INVALID_FILE_ATTRIBUTES )
    {
        char* slash = strrchr(full, '\\');
        /* Nothing left but a root's own slashes ("\\server" is gone too). */
        if( !slash || slash <= full + 1 )
            return EDITOR_HOST_REFUSED;
        /* "C:\x" gives way to "C:\", never to "C:" (that is the drive's
         * current directory, wherever it is). */
        if( slash == full + 2 && full[1] == ':' )
        {
            if( slash[1] == '\0' )
                return EDITOR_HOST_REFUSED;
            slash[1] = '\0';
        }
        else
            *slash = '\0';
        attributes = GetFileAttributesA(full);
    }
    is_folder = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    /* A folder given with its trailing backslash: that backslash would sit
     * before the closing quote, where a command line reads `\"` as a quote.
     * A drive's root keeps its own ("C:\"). */
    {
        size_t const full_length = strlen(full);
        if( full_length > 3 && full[full_length - 1] == '\\' )
            full[full_length - 1] = '\0';
    }

    if( !tmpl || !tmpl[0] )
        tmpl = Editor_RevealCommandDefaultWindows(is_folder);
    if( Editor_OpenCommandLine(tmpl, full, 1, command, sizeof(command)) == 0 )
        return EDITOR_HOST_REFUSED;
    if( out_cmdline && out_size > 0 )
        snprintf(out_cmdline, out_size, "%s", command);
    if( Editor_HostLocalLaunchHeld('r') )
        return local_say_held('r', command), EDITOR_HOST_OK;
    /* Started as Open in editor starts its command: cmd.exe, no console, not
     * waited on. explorer.exe hands the request to the running shell and
     * exits 1 even when the window opened; nobody here reads that code, so
     * nobody mistakes it for a failure. */
    snprintf(cmd_line, sizeof(cmd_line), "cmd.exe /d /c %s", command);
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    memset(&process, 0, sizeof(process));
    if( !CreateProcessA(NULL, cmd_line, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, NULL, &startup,
            &process) )
        return EDITOR_HOST_IO_ERROR;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return EDITOR_HOST_OK;
}

#else

#include <spawn.h>
#include <sys/wait.h>
extern char** environ;

/* /bin/sh with `argv`, its pid in *pid; posix_spawn's answer. Bionic has no
 * posix_spawn below API 28, and the Android lane targets 21 -- nor has a phone
 * an editor or a file manager to hand a path to -- so there it never starts. */
static int
spawn_shell(
    char* argv[],
    pid_t* pid)
{
#if defined(__ANDROID__) && __ANDROID_API__ < 28
    (void)argv;
    (void)pid;
    return -1;
#else
    return posix_spawn(pid, "/bin/sh", NULL, NULL, argv, environ);
#endif
}

/** `name` is an executable in a PATH directory. */
static int
on_path(const char* name)
{
    const char* path = getenv("PATH");
    char candidate[1200];

    while( path && *path )
    {
        const char* colon = strchr(path, ':');
        size_t const length = colon ? (size_t)(colon - path) : strlen(path);
        if( length > 0 && length < 1000 )
        {
            snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)length, path, name);
            if( access(candidate, X_OK) == 0 )
                return 1;
        }
        path = colon ? colon + 1 : NULL;
    }
    return 0;
}

#if defined(__APPLE__)
#define LOCAL_OPEN_OS 'm'
#else
#define LOCAL_OPEN_OS 'x'
#endif

/** The template Open in editor runs: the user's own (a folder's own first,
 *  when a folder is opened), else the default for what this machine has. */
static const char*
local_open_template(
    int folder,
    int* out_from_env)
{
    const char* tmpl = folder ? getenv("TORIRS_EDITOR_OPEN_FOLDER_CMD") : NULL;

    if( !tmpl || !tmpl[0] )
        tmpl = getenv("TORIRS_EDITOR_OPEN_CMD");
    *out_from_env = tmpl && tmpl[0];
    if( *out_from_env )
        return tmpl;
    /* The user's chosen editor counts as found: it is theirs to start. */
    if( g_open_template[0] )
        return *out_from_env = 1, g_open_template;
    return folder ? Editor_OpenFolderCommandDefault(on_path("code"), LOCAL_OPEN_OS)
                  : Editor_OpenCommandDefault(on_path("code"), LOCAL_OPEN_OS == 'm');
}

const char*
Editor_HostLocalEditorWho(int folder)
{
    int from_env;

    (void)local_open_template(folder, &from_env);
    if( Editor_HostLocalOpenTemplateSource(NULL, 0) == 'p' )
        return "your external editor command";
    if( folder && !from_env && !on_path("code") )
        return LOCAL_OPEN_OS == 'm' ? "Finder" : "the file manager";
    return Editor_OpenCommandWho(from_env, on_path("code"), LOCAL_OPEN_OS);
}

int
Editor_HostLocalEditorFound(void)
{
    int from_env;

    (void)local_open_template(0, &from_env);
    return from_env || on_path("code");
}

enum EditorHost_Status
Editor_HostLocalOpenInEditor(
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size)
{
    return Editor_HostLocalOpenFolderInEditor(NULL, path, line, out_cmdline, out_size);
}

/* Under WSL, `path` as a Windows program reads it: resolved through
 * symlinks, then `wslpath -w`. 0 (out untouched) when either step fails: the
 * Linux path is then handed on as it is, and the program says it cannot
 * find it. */
static int
local_wsl_windows_path(
    const char* path,
    char* out,
    size_t out_size)
{
#if defined(__ANDROID__) || defined(__APPLE__)
    (void)path;
    (void)out;
    (void)out_size;
    return 0;
#else
    char real[4096];
    char command[4400];
    char quoted[4300];
    char got[2048];
    FILE* pipe;
    size_t n;

    if( !realpath(path, real) )
        snprintf(real, sizeof(real), "%s", path);
    {
        size_t const quoted_length = Editor_OpenCommandQuote(real, strlen(real), quoted, 0, sizeof(quoted));
        if( quoted_length == 0 )
            return 0;
        quoted[quoted_length] = '\0';
    }
    snprintf(command, sizeof(command), "wslpath -w %s 2>/dev/null", quoted);
    pipe = popen(command, "r");
    if( !pipe )
        return 0;
    n = fread(got, 1, sizeof(got) - 1, pipe);
    pclose(pipe);
    got[n] = '\0';
    while( n > 0 && (got[n - 1] == '\n' || got[n - 1] == '\r') )
        got[--n] = '\0';
    if( n == 0 || n >= out_size )
        return 0;
    memcpy(out, got, n + 1);
    return 1;
#endif
}

/** 1 when this process runs under WSL (editor_open_cmd.h's rule). */
static int
local_is_wsl(void)
{
    char osrelease[256] = "";
    FILE* file = fopen("/proc/sys/kernel/osrelease", "rb");

    if( file )
    {
        size_t const n = fread(osrelease, 1, sizeof(osrelease) - 1, file);
        osrelease[n] = '\0';
        fclose(file);
    }
    return Editor_OpenCommandIsWsl(getenv("WSL_DISTRO_NAME"), getenv("WSL_INTEROP"), osrelease);
}

enum EditorHost_Status
Editor_HostLocalOpenFolderInEditor(
    const char* folder,
    const char* path,
    int line,
    char* out_cmdline,
    size_t out_size)
{
    return Editor_HostLocalOpenAt(folder, path, line, 1, 0, out_cmdline, out_size);
}

enum EditorHost_Status
Editor_HostLocalOpenAt(
    const char* folder,
    const char* path,
    int line,
    int col,
    int dry_run,
    char* out_cmdline,
    size_t out_size)
{
    int from_env;
    const char* tmpl;
    char command[2048];
    char shell_line[2100];
    char win_path[2048];
    char win_folder[2048];
    char* argv[4];
    pid_t pid;
    int status = 0;

    assert(path);
    if( out_cmdline && out_size > 0 )
        out_cmdline[0] = '\0';
    tmpl = local_open_template(folder != NULL, &from_env);
    if( Editor_OpenCommandIsWindowsProgram(tmpl) && local_is_wsl() )
    {
        if( local_wsl_windows_path(path, win_path, sizeof(win_path)) )
            path = win_path;
        if( folder && local_wsl_windows_path(folder, win_folder, sizeof(win_folder)) )
            folder = win_folder;
    }
    if( Editor_OpenCommandLineAt(tmpl, folder, path, line, col, command, sizeof(command)) == 0 )
        return EDITOR_HOST_REFUSED;
    if( out_cmdline && out_size > 0 )
        snprintf(out_cmdline, out_size, "%s", command);
    if( dry_run )
        return EDITOR_HOST_OK;
    if( Editor_HostLocalLaunchHeld('e') )
        return local_say_held('e', command), EDITOR_HOST_OK;
    /* Backgrounded inside the shell, which exits at once: waiting on it is
     * waiting on nothing, and the editor is never this process's child. */
    snprintf(shell_line, sizeof(shell_line), "( %s ) >/dev/null 2>&1 &", command);
    argv[0] = "/bin/sh";
    argv[1] = "-c";
    argv[2] = shell_line;
    argv[3] = NULL;
    if( spawn_shell(argv, &pid) != 0 )
        return EDITOR_HOST_IO_ERROR;
    while( waitpid(pid, &status, 0) < 0 )
    {
        if( errno != EINTR )
            break;
    }
    return EDITOR_HOST_OK;
}

/* Finder (`open -R` selects a file in its folder, `open` opens a folder), or
 * elsewhere xdg-open on the folder: it opens things and selects nothing, so
 * a file's folder is what it can show. A path that is not on disk yet shows
 * its nearest folder that is, opened -- the place the file will appear.
 * REFUSED when the path does not fit or nothing of it exists. */
enum EditorHost_Status
Editor_HostLocalRevealInFileManager(
    const char* path,
    char* out_cmdline,
    size_t out_size)
{
    const char* tmpl = getenv("TORIRS_EDITOR_REVEAL_CMD");
    char target[1024];
    char command[2048];
    char shell_line[2100];
    struct stat info;
    int is_folder;
    char* argv[4];
    pid_t pid;
    int status = 0;

    assert(path);
    if( out_cmdline && out_size > 0 )
        out_cmdline[0] = '\0';
    if( !path[0] || strlen(path) >= sizeof(target) )
        return EDITOR_HOST_REFUSED;
    snprintf(target, sizeof(target), "%s", path);
    while( stat(target, &info) != 0 )
    {
        char* slash = strrchr(target, '/');
        if( !slash )
            return EDITOR_HOST_REFUSED;
        if( slash != target )
            *slash = '\0';
        else if( target[1] != '\0' )
            target[1] = '\0';
        else
            return EDITOR_HOST_REFUSED;
    }
    is_folder = S_ISDIR(info.st_mode);

    if( !tmpl || !tmpl[0] )
    {
#if defined(__APPLE__)
        tmpl = Editor_RevealCommandDefault(is_folder, 1);
#else
        if( !is_folder )
        {
            char* slash = strrchr(target, '/');
            if( !slash )
                snprintf(target, sizeof(target), ".");
            else if( slash == target )
                target[1] = '\0';
            else
                *slash = '\0';
            is_folder = 1;
        }
        tmpl = Editor_RevealCommandDefault(is_folder, 0);
#endif
    }
    if( Editor_OpenCommandLine(tmpl, target, 1, command, sizeof(command)) == 0 )
        return EDITOR_HOST_REFUSED;
    if( out_cmdline && out_size > 0 )
        snprintf(out_cmdline, out_size, "%s", command);
    if( Editor_HostLocalLaunchHeld('r') )
        return local_say_held('r', command), EDITOR_HOST_OK;
    /* Backgrounded inside the shell, as Open in editor's command is: the
     * shell exits at once and the file manager is never this process's. */
    snprintf(shell_line, sizeof(shell_line), "( %s ) >/dev/null 2>&1 &", command);
    argv[0] = "/bin/sh";
    argv[1] = "-c";
    argv[2] = shell_line;
    argv[3] = NULL;
    if( spawn_shell(argv, &pid) != 0 )
        return EDITOR_HOST_IO_ERROR;
    while( waitpid(pid, &status, 0) < 0 )
    {
        if( errno != EINTR )
            break;
    }
    return EDITOR_HOST_OK;
}

#endif

void
Editor_HostLocalSetLockPath(
    struct EditorHost* host,
    const char* path,
    const char* label)
{
    struct local_host* local;

    assert(host);
    assert(host->vtable == &local_vtable);
    assert(path);
    assert(label);
    local = host->user_data;
    /* Only before the lock is taken: a held lock stays where it was made. */
    assert(local->lock_path[0] == '\0');
    snprintf(local->lock_file, sizeof(local->lock_file), "%s", path);
    snprintf(local->lock_label, sizeof(local->lock_label), "%s", label);
}
