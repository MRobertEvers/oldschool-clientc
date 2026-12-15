/*
 * torirspack submit (torirspack_submit.h): the map editor's Submit build of a
 * world's pair without a makefile parse.
 *
 * Why it is a program and not a make recipe: on Windows a Submit that changed
 * one script spent ~7 s in make itself (its parse, the tools' sub-make that
 * found them up to date, the shell lines) and ~1 s in each python start
 * (2026-12-13, package p6), against seconds of real work. Both callers, the
 * editor server and `make maped-world-pair`, run this, so the steps cannot
 * drift apart.
 */
#include "torirspack_submit.h"
#include "torirspack_gen.h"
#include "torirspack_seed.h"

#include "../devstore/devstore.h"

#include "../devstore/devstore_scripts.h"
#include "../devstore/devstore_write.h"
#include "../serverscript/ssc_service.h"

#include "archive.h"
#include "checksum.h"
#include "reference_table.h"
#include "../torirsserver/torirs_pack_inputs.h"
#include "cp_exact.h"
#include "cp_prevbuild.h"
#include "cp_records.h"

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <dirent.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define SUBMIT_PATH 2048
#define SUBMIT_ARGS 64
#define SUBMIT_ROOTS 16
/* tools/unchanged_stamp.py */
#define SUBMIT_STAMP_HEADER "pack-revconfig-stamp 1"
#define SUBMIT_RACY_NS 2000000000LL

/* ------------------------------------------------------------------ */
/* Argument lists                                                      */
/* ------------------------------------------------------------------ */

struct submit_argv
{
    char* v[SUBMIT_ARGS + 1];
    int n;
};

static void
av_add(
    struct submit_argv* a,
    const char* s)
{
    assert(a);
    assert(s);
    assert(a->n < SUBMIT_ARGS);
    a->v[a->n] = strdup(s);
    assert(a->v[a->n]);
    a->n++;
    a->v[a->n] = NULL;
}

static void
av_free(struct submit_argv* a)
{
    for( int i = 0; i < a->n; i++ )
        free(a->v[i]);
    a->n = 0;
    a->v[0] = NULL;
}

/* ------------------------------------------------------------------ */
/* Files                                                               */
/* ------------------------------------------------------------------ */

/* One spelling of a path for messages and arguments: forward slashes, no
 * trailing slash (the makefile's $(abspath) spelling of the same folder). */
static void
submit_slashes(char* path)
{
    size_t n;

    for( char* p = path; *p; p++ )
    {
        if( *p == '\\' )
            *p = '/';
    }
    n = strlen(path);
    while( n > 1 && path[n - 1] == '/' )
        path[--n] = '\0';
}

#ifdef _WIN32
static int
submit_wide(
    const char* path,
    wchar_t* out,
    int out_count)
{
    return MultiByteToWideChar(CP_UTF8, 0, path, -1, out, out_count) > 0;
}
#endif

/* Size and full-resolution mtime (ns since the epoch) as python's os.stat
 * gives them: 0 when the path does not exist. *kind: 1 file, 2 folder. */
static int
submit_stat(
    const char* path,
    long long* size,
    long long* mtime_ns,
    int* kind)
{
#ifdef _WIN32
    wchar_t wide[SUBMIT_PATH];
    WIN32_FILE_ATTRIBUTE_DATA data;
    unsigned long long ticks;

    if( !submit_wide(path, wide, SUBMIT_PATH) || !GetFileAttributesExW(wide, GetFileExInfoStandard, &data) )
        return 0;
    ticks = ((unsigned long long)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
    *size = (long long)(((unsigned long long)data.nFileSizeHigh << 32) | data.nFileSizeLow);
    *mtime_ns = ((long long)ticks - 116444736000000000LL) * 100;
    *kind = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 2 : 1;
    return 1;
#else
    struct stat info;

    if( stat(path, &info) != 0 )
        return 0;
    *size = (long long)info.st_size;
#if defined(__APPLE__)
    *mtime_ns = (long long)info.st_mtimespec.tv_sec * 1000000000LL + info.st_mtimespec.tv_nsec;
#else
    *mtime_ns = (long long)info.st_mtim.tv_sec * 1000000000LL + info.st_mtim.tv_nsec;
#endif
    *kind = S_ISDIR(info.st_mode) ? 2 : S_ISREG(info.st_mode) ? 1 : 0;
    return 1;
#endif
}

static int
submit_kind(const char* path)
{
    long long size;
    long long mtime;
    int kind = 0;

    if( !submit_stat(path, &size, &mtime, &kind) )
        return 0;
    return kind;
}

static int
submit_name_compare(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

/* python's "%016x" % hash_text("\0".join(sorted(os.listdir(path)))), or "-"
 * when the folder cannot be listed. */
static void
submit_dir_hash(
    const char* path,
    char* out,
    size_t out_size)
{
    char** names = NULL;
    int count = 0;
    int capacity = 0;
    unsigned long long h = 1469598103934665603ULL;

#ifdef _WIN32
    wchar_t wide[SUBMIT_PATH + 4];
    WIN32_FIND_DATAW found;
    HANDLE find;
    char pattern[SUBMIT_PATH + 4];

    snprintf(pattern, sizeof(pattern), "%s\\*", path);
    if( !submit_wide(pattern, wide, SUBMIT_PATH + 4) )
    {
        snprintf(out, out_size, "-");
        return;
    }
    find = FindFirstFileExW(wide, FindExInfoBasic, &found, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if( find == INVALID_HANDLE_VALUE )
    {
        snprintf(out, out_size, "-");
        return;
    }
    do
    {
        char name[MAX_PATH * 4];
        if( wcscmp(found.cFileName, L".") == 0 || wcscmp(found.cFileName, L"..") == 0 )
            continue;
        if( WideCharToMultiByte(CP_UTF8, 0, found.cFileName, -1, name, (int)sizeof(name), NULL, NULL) <= 0 )
            continue;
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            names = realloc(names, (size_t)capacity * sizeof(*names));
            assert(names);
        }
        names[count] = strdup(name);
        assert(names[count]);
        count++;
    } while( FindNextFileW(find, &found) );
    FindClose(find);
#else
    DIR* dir = opendir(path);
    struct dirent* entry;

    if( !dir )
    {
        snprintf(out, out_size, "-");
        return;
    }
    while( (entry = readdir(dir)) != NULL )
    {
        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            names = realloc(names, (size_t)capacity * sizeof(*names));
            assert(names);
        }
        names[count] = strdup(entry->d_name);
        assert(names[count]);
        count++;
    }
    closedir(dir);
#endif
    if( count > 1 )
        qsort(names, (size_t)count, sizeof(*names), submit_name_compare);
    for( int i = 0; i < count; i++ )
    {
        if( i > 0 )
            h = (h ^ 0u) * 1099511628211ULL;
        for( const unsigned char* p = (const unsigned char*)names[i]; *p; p++ )
            h = (h ^ *p) * 1099511628211ULL;
        free(names[i]);
    }
    free(names);
    snprintf(out, out_size, "%016llx", h);
}

static char*
submit_read_whole(
    const char* path,
    size_t* length)
{
    FILE* file = fopen(path, "rb");
    char* text;
    long size;

    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return NULL;
    }
    text = malloc((size_t)size + 1);
    assert(text);
    if( fread(text, 1, (size_t)size, file) != (size_t)size )
    {
        free(text);
        fclose(file);
        return NULL;
    }
    fclose(file);
    text[size] = '\0';
    *length = (size_t)size;
    return text;
}

/* ------------------------------------------------------------------ */
/* The python generators' stamp (tools/unchanged_stamp.py)             */
/* ------------------------------------------------------------------ */

/* One stamp's body lines, checked side by side (TorirsPack_StampUnchanged). */
struct stamp_lines
{
    char** lines;
    uint8_t* moved;
    int count;
    int capacity;
    long long began;
};

/* Does line `i` (F, D or E) still hold? Its `moved` byte says no. */
static void
stamp_line_check(
    void* user,
    int i)
{
    struct stamp_lines* lines = user;
    char* line = lines->lines[i];
    char* rest = line + 2;
    int same = 0;

    if( line[0] == 'F' )
    {
        long long size_stated = strtoll(rest, &rest, 10);
        long long mtime_stated = strtoll(rest, &rest, 10);
        long long size;
        long long mtime;
        int kind = 0;

        if( *rest == ' ' )
        {
            rest++;
            if( !submit_stat(rest, &size, &mtime, &kind) )
                same = size_stated == -1;
            else
                same = size == size_stated && mtime == mtime_stated && mtime_stated + SUBMIT_RACY_NS < lines->began;
        }
    }
    else if( line[0] == 'D' )
    {
        char stated[32];
        char now[32];
        char* space = strchr(rest, ' ');

        if( space && (size_t)(space - rest) < sizeof(stated) )
        {
            snprintf(stated, sizeof(stated), "%.*s", (int)(space - rest), rest);
            submit_dir_hash(space + 1, now, sizeof(now));
            same = strcmp(stated, now) == 0;
        }
    }
    else if( line[0] == 'E' )
    {
        int const stated = (int)strtol(rest, &rest, 10);

        if( *rest == ' ' )
            same = submit_kind(rest + 1) == stated;
    }
    lines->moved[i] = !same;
}

int
TorirsPack_StampUnchanged(
    const char* stamp_path,
    int argc,
    const char* const* argv)
{
    size_t length = 0;
    char* text;
    char* line;
    char* next;
    long long began;
    int same = 1;

    assert(stamp_path);
    assert(argv || argc == 0);

    text = submit_read_whole(stamp_path, &length);
    if( !text )
        return 0;
    /* A stamp python wrote on Windows ends its lines "\r\n". */
    {
        char* to = text;
        for( const char* from = text; *from; from++ )
        {
            if( *from != '\r' )
                *to++ = *from;
        }
        *to = '\0';
    }
    /* The head: "<header> <began ns> <argv joined by 0x1f>". */
    next = strchr(text, '\n');
    if( next )
        *next++ = '\0';
    line = text;
    if( strncmp(line, SUBMIT_STAMP_HEADER " ", strlen(SUBMIT_STAMP_HEADER) + 1) != 0 )
    {
        free(text);
        return 0;
    }
    line += strlen(SUBMIT_STAMP_HEADER) + 1;
    began = strtoll(line, &line, 10);
    if( *line != ' ' )
    {
        free(text);
        return 0;
    }
    line++;
    for( int i = 0; i < argc && same; i++ )
    {
        size_t const n = strlen(argv[i]);
        if( strncmp(line, argv[i], n) != 0 )
            same = 0;
        line += same ? n : 0;
        if( same && i + 1 < argc )
            same = *line++ == '\x1f';
    }
    if( !same || *line != '\0' )
    {
        if( getenv("TORIRSPACK_REUSE_WHY") )
            printf("maped-world-pair: %s: recorded for other arguments\n", stamp_path);
        free(text);
        return 0;
    }
    /* The lines, each asked of the file system side by side (a compile's
     * stamp is ~10,000 of them: a GetFileAttributesEx or a listing each, one
     * after another, was most of a Windows "no change"; 2026-12-14). The
     * first that moved, in the file's order, is the one said. */
    {
        struct stamp_lines lines;

        memset(&lines, 0, sizeof(lines));
        lines.began = began;
        while( same && next && *next )
        {
            line = next;
            next = strchr(line, '\n');
            if( next )
                *next++ = '\0';
            if( !line[0] )
                continue;
            if( line[1] != ' ' || (line[0] != 'F' && line[0] != 'D' && line[0] != 'E') )
            {
                same = 0;
                break;
            }
            if( lines.count == lines.capacity )
            {
                lines.capacity = lines.capacity ? lines.capacity * 2 : 1024;
                lines.lines = realloc(lines.lines, (size_t)lines.capacity * sizeof(*lines.lines));
                lines.moved = realloc(lines.moved, (size_t)lines.capacity);
                assert(lines.lines);
                assert(lines.moved);
            }
            lines.lines[lines.count] = line;
            lines.moved[lines.count] = 0;
            lines.count++;
        }
        if( same && lines.count > 0 )
            cp_parallel_for(lines.count, stamp_line_check, &lines);
        for( int i = 0; same && i < lines.count; i++ )
        {
            same = !lines.moved[i];
            if( !same && getenv("TORIRSPACK_REUSE_WHY") )
                printf("maped-world-pair: %s: moved: %c %s\n", stamp_path, lines.lines[i][0], lines.lines[i] + 2);
        }
        free(lines.lines);
        free(lines.moved);
    }
    free(text);
    return same;
}

/* ------------------------------------------------------------------ */
/* Child processes                                                     */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
/* One argument as CommandLineToArgvW reads it back. */
static void
submit_quote(
    const char* arg,
    char* out,
    size_t out_size,
    size_t* at)
{
    int plain = arg[0] != '\0';

    for( const char* p = arg; *p; p++ )
    {
        if( *p == ' ' || *p == '\t' || *p == '"' )
            plain = 0;
    }
    if( plain )
    {
        *at += (size_t)snprintf(out + *at, *at < out_size ? out_size - *at : 0, "%s", arg);
        return;
    }
    *at += (size_t)snprintf(out + *at, *at < out_size ? out_size - *at : 0, "\"");
    for( const char* p = arg;; p++ )
    {
        int slashes = 0;
        while( *p == '\\' )
        {
            slashes++;
            p++;
        }
        if( !*p )
        {
            for( int i = 0; i < slashes * 2; i++ )
                *at += (size_t)snprintf(out + *at, *at < out_size ? out_size - *at : 0, "\\");
            break;
        }
        if( *p == '"' )
            slashes = slashes * 2 + 1;
        for( int i = 0; i < slashes; i++ )
            *at += (size_t)snprintf(out + *at, *at < out_size ? out_size - *at : 0, "\\");
        *at += (size_t)snprintf(out + *at, *at < out_size ? out_size - *at : 0, "%c", *p);
    }
    *at += (size_t)snprintf(out + *at, *at < out_size ? out_size - *at : 0, "\"");
}
#endif

/* Runs argv (searched on PATH) to its end: its exit status, or -1 when it
 * could not start. `log`: its stdout and stderr go to that file; NULL: both go
 * to this process's stderr.
 *
 * A child never shares serve's stdin or stdout. Stdin is the editor server's
 * pipe with a read pending on it: on Windows a synchronous pipe handle queues
 * every query behind that read, so a child that asks about its stdin at start
 * (python does) waits until the editor sends a byte. Stdout carries the
 * protocol: a child's line there would corrupt an answer. So stdin is the null
 * device, and on Windows the child inherits those two handles only. */
static int
submit_run(
    const struct submit_argv* argv,
    const char* log)
{
    fflush(stdout);
    fflush(stderr);
#ifdef _WIN32
    {
        size_t const size = 32768;
        char* line = malloc(size);
        size_t at = 0;
        SECURITY_ATTRIBUTES inherit = { sizeof(inherit), NULL, TRUE };
        STARTUPINFOEXA startup;
        PROCESS_INFORMATION process;
        HANDLE in;
        HANDLE out = INVALID_HANDLE_VALUE;
        HANDLE handles[2];
        SIZE_T list_size = 0;
        DWORD code = 1;
        BOOL started;

        assert(line);
        line[0] = '\0';
        for( int i = 0; i < argv->n; i++ )
        {
            if( i > 0 )
                at += (size_t)snprintf(line + at, at < size ? size - at : 0, " ");
            submit_quote(argv->v[i], line, size, &at);
        }
        if( at >= size )
        {
            fprintf(stderr, "maped-world-pair: the command line of %s is too long\n", argv->v[0]);
            free(line);
            return -1;
        }
        in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, NULL);
        assert(in != INVALID_HANDLE_VALUE);
        if( log )
        {
            out = CreateFileA(log, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherit,
                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if( out == INVALID_HANDLE_VALUE )
            {
                fprintf(stderr, "maped-world-pair: cannot write %s\n", log);
                CloseHandle(in);
                free(line);
                return -1;
            }
        }
        else
        {
            HANDLE err = GetStdHandle(STD_ERROR_HANDLE);

            if( err == NULL || err == INVALID_HANDLE_VALUE ||
                !DuplicateHandle(GetCurrentProcess(), err, GetCurrentProcess(), &out, 0, TRUE, DUPLICATE_SAME_ACCESS) )
                out = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
            assert(out != INVALID_HANDLE_VALUE);
        }
        handles[0] = in;
        handles[1] = out;
        memset(&startup, 0, sizeof(startup));
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = in;
        startup.StartupInfo.hStdOutput = out;
        startup.StartupInfo.hStdError = out;
        InitializeProcThreadAttributeList(NULL, 1, 0, &list_size);
        startup.lpAttributeList = malloc(list_size);
        assert(startup.lpAttributeList);
        if( !InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &list_size) ||
            !UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                sizeof(handles), NULL, NULL) )
        {
            fprintf(stderr, "maped-world-pair: cannot limit the handles %s inherits (error %lu)\n", argv->v[0],
                (unsigned long)GetLastError());
            abort();
        }
        started = CreateProcessA(NULL, line, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL,
            &startup.StartupInfo, &process);
        DeleteProcThreadAttributeList(startup.lpAttributeList);
        free(startup.lpAttributeList);
        free(line);
        CloseHandle(in);
        CloseHandle(out);
        if( !started )
            return -1;
        WaitForSingleObject(process.hProcess, INFINITE);
        if( !GetExitCodeProcess(process.hProcess, &code) )
            code = 1;
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return (int)code;
    }
#else
    {
        pid_t pid = fork();
        int status = 0;

        if( pid < 0 )
            return -1;
        if( pid == 0 )
        {
            int none = open("/dev/null", O_RDONLY);

            if( none < 0 )
                _exit(126);
            dup2(none, 0);
            close(none);
            if( log )
            {
                int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                if( fd < 0 )
                    _exit(126);
                dup2(fd, 1);
                dup2(fd, 2);
                close(fd);
            }
            else
                dup2(2, 1);
            execvp(argv->v[0], argv->v);
            _exit(127);
        }
        while( waitpid(pid, &status, 0) < 0 )
        {
            if( errno != EINTR )
                return -1;
        }
        if( WIFEXITED(status) )
            return WEXITSTATUS(status) == 127 ? -1 : WEXITSTATUS(status);
        return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    }
#endif
}

/* ------------------------------------------------------------------ */
/* The world's layout (tools/revconfig_new.py world_layout)            */
/* ------------------------------------------------------------------ */

struct submit_world
{
    char rev[64];
    char roots[SUBMIT_ROOTS][256];
    int root_count;
    char wide[256];
};

static void
submit_trim(char* s)
{
    size_t n = strlen(s);
    char* start = s;

    while( n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n') )
        s[--n] = '\0';
    while( *start == ' ' || *start == '\t' )
        start++;
    if( start != s )
        memmove(s, start, strlen(start) + 1);
}

/* `key` of `[section]` in the ini at `path`, as python's configparser with
 * inline_comment_prefixes=(";",) reads a one-line value; 0 when it is not
 * there. */
static int
submit_ini_get(
    const char* path,
    const char* section,
    const char* key,
    char* out,
    size_t out_size)
{
    FILE* file = fopen(path, "rb");
    char line[4096];
    int in_section = 0;
    int found = 0;

    if( !file )
        return 0;
    while( !found && fgets(line, sizeof(line), file) )
    {
        char* eq;
        char name[256];

        if( line[0] == ';' || line[0] == '#' )
            continue;
        if( line[0] == '[' )
        {
            char* close = strchr(line, ']');
            in_section = close && (size_t)(close - line - 1) == strlen(section)
                         && strncmp(line + 1, section, strlen(section)) == 0;
            continue;
        }
        if( !in_section || line[0] == ' ' || line[0] == '\t' )
            continue;
        eq = strchr(line, '=');
        if( !eq || (size_t)(eq - line) >= sizeof(name) )
            continue;
        snprintf(name, sizeof(name), "%.*s", (int)(eq - line), line);
        submit_trim(name);
        if( strcmp(name, key) != 0 )
            continue;
        snprintf(out, out_size, "%s", eq + 1);
        /* An inline comment needs whitespace before its `;` (configparser). */
        for( char* p = out; *p; p++ )
        {
            if( *p == ';' && p > out && (p[-1] == ' ' || p[-1] == '\t') )
            {
                *p = '\0';
                break;
            }
        }
        submit_trim(out);
        found = 1;
    }
    fclose(file);
    return found;
}

static int
submit_labelled(const char* name)
{
    if( strncmp(name, "osrs", 4) != 0 || !name[4] )
        return 0;
    for( const char* p = name + 4; *p; p++ )
    {
        if( *p < '0' || *p > '9' )
            return 0;
    }
    return 1;
}

/* The folders of the tables pack/<rev>/world.ini's [names] section names
 * (`stat = server/scripts/osrs1/_tables/stat.pack` -> server/scripts/osrs1/_tables),
 * each once, sorted, as `make torirsserver-servcache-world` (WORLD_INI_READ)
 * gives them to sscompile. A revision with no world.ini (osrs243, the tree's)
 * has none. */
static int
submit_labelled_tables(
    const char* content,
    const char* world,
    struct submit_world* out,
    char* why,
    size_t why_size)
{
    char path[SUBMIT_PATH];
    char line[4096];
    int in_names = 0;
    FILE* file;

    snprintf(path, sizeof(path), "%s/pack/%s/world.ini", content, world);
    file = fopen(path, "rb");
    if( !file )
        return 1;
    while( fgets(line, sizeof(line), file) )
    {
        char* eq;
        char* slash;
        char dir[256];
        int seen = 0;

        submit_trim(line);
        if( line[0] == ';' || line[0] == '#' || !line[0] )
            continue;
        if( line[0] == '[' )
        {
            in_names = strcmp(line, "[names]") == 0;
            continue;
        }
        eq = strchr(line, '=');
        if( !in_names || !eq )
            continue;
        snprintf(dir, sizeof(dir), "%s", eq + 1);
        /* An inline comment needs whitespace before its `;` (configparser). */
        for( char* p = dir; *p; p++ )
            if( *p == ';' && p > dir && (p[-1] == ' ' || p[-1] == '\t') )
            {
                *p = '\0';
                break;
            }
        submit_trim(dir);
        slash = strrchr(dir, '/');
        if( !slash )
            continue;
        *slash = '\0';
        for( int r = 0; r < out->root_count && !seen; r++ )
            seen = strcmp(out->roots[r], dir) == 0;
        if( seen )
            continue;
        if( out->root_count == SUBMIT_ROOTS )
        {
            fclose(file);
            snprintf(why, why_size, "%s names tables in more than %d folders", path, SUBMIT_ROOTS);
            return 0;
        }
        snprintf(out->roots[out->root_count++], sizeof(out->roots[0]), "%s", dir);
    }
    fclose(file);
    /* Sorted, as the makefile's python gives them. */
    for( int i = 1; i < out->root_count; i++ )
        for( int j = i; j > 0 && strcmp(out->roots[j - 1], out->roots[j]) > 0; j-- )
        {
            char swap[sizeof(out->roots[0])];
            memcpy(swap, out->roots[j], sizeof(swap));
            memcpy(out->roots[j], out->roots[j - 1], sizeof(swap));
            memcpy(out->roots[j - 1], swap, sizeof(swap));
        }
    return 1;
}

static int
submit_world_layout(
    const char* content,
    const char* world,
    struct submit_world* out,
    char* why,
    size_t why_size)
{
    char path[SUBMIT_PATH];
    char value[4096];

    memset(out, 0, sizeof(*out));
    snprintf(path, sizeof(path), "%s/pack/%s", content, world);
    if( submit_kind(path) != 2 )
    {
        snprintf(why, why_size, "no world %s: pack/%s/ does not exist", world, world);
        return 0;
    }
    snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content, world, world);
    if( submit_kind(path) == 1 )
    {
        char meta[SUBMIT_PATH];
        char* at = value;

        if( !submit_ini_get(path, "sources", "rev", out->rev, sizeof(out->rev)) || !out->rev[0] )
        {
            snprintf(meta, sizeof(meta), "%s/meta.ini", content);
            submit_ini_get(meta, "cache", "rev_name", out->rev, sizeof(out->rev));
        }
        if( !submit_ini_get(path, "sources", "configs", value, sizeof(value)) )
            value[0] = '\0';
        while( *at )
        {
            char own[128];
            char* token;
            while( *at == ' ' || *at == '\t' )
                at++;
            if( !*at )
                break;
            token = at;
            while( *at && *at != ' ' && *at != '\t' )
                at++;
            if( *at )
                *at++ = '\0';
            snprintf(own, sizeof(own), "configs/%s", out->rev);
            if( strncmp(token, "configs/", 8) != 0 || strcmp(token, own) == 0 )
                continue;
            if( out->root_count == SUBMIT_ROOTS )
            {
                snprintf(why, why_size, "pack/%s/pack_revconfig_%s.ini names more than %d world roots", world, world,
                    SUBMIT_ROOTS);
                return 0;
            }
            snprintf(out->roots[out->root_count++], sizeof(out->roots[0]), "%s", token);
        }
        if( !submit_ini_get(path, "ids", "wide", out->wide, sizeof(out->wide)) || !out->wide[0] )
            snprintf(out->wide, sizeof(out->wide), "none");
        if( !out->rev[0] )
        {
            snprintf(why, why_size, "pack/%s/pack_revconfig_%s.ini states no [sources] rev and meta.ini no rev_name",
                world, world);
            return 0;
        }
        /* A labelled revision has no world roots; its scripts compile against
         * the folders of the tables its world.ini names (osrs1's
         * server/scripts/osrs1/_tables), as `make torirsserver-servcache-world`
         * compiles them. */
        if( submit_labelled(world) )
        {
            out->root_count = 0;
            if( !submit_labelled_tables(content, world, out, why, why_size) )
                return 0;
        }
        return 1;
    }
    snprintf(why, why_size, "pack/%s/pack_revconfig_%s.ini: missing (a world is made by tools/revconfig_new.py new "
                            "or new-from, which writes it)",
        world, world);
    return 0;
}

/* ------------------------------------------------------------------ */
/* The tools                                                           */
/* ------------------------------------------------------------------ */

/* The newest file directly in `dir` (its mtime), and its name. */
static void
submit_newest_in(
    const char* dir,
    long long* newest,
    char* name,
    size_t name_size)
{
#ifdef _WIN32
    char pattern[SUBMIT_PATH];
    WIN32_FIND_DATAA found;
    HANDLE find;

    snprintf(pattern, sizeof(pattern), "%s/*", dir);
    find = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if( find == INVALID_HANDLE_VALUE )
        return;
    do
    {
        unsigned long long ticks;
        long long ns;
        size_t n = strlen(found.cFileName);
        if( found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
            continue;
        if( !(n > 2 && (strcmp(found.cFileName + n - 2, ".c") == 0 || strcmp(found.cFileName + n - 2, ".h") == 0)) )
            continue;
        ticks = ((unsigned long long)found.ftLastWriteTime.dwHighDateTime << 32) | found.ftLastWriteTime.dwLowDateTime;
        ns = ((long long)ticks - 116444736000000000LL) * 100;
        if( ns > *newest )
        {
            *newest = ns;
            snprintf(name, name_size, "%s/%s", dir, found.cFileName);
        }
    } while( FindNextFileA(find, &found) );
    FindClose(find);
#else
    DIR* d = opendir(dir);
    struct dirent* entry;

    if( !d )
        return;
    while( (entry = readdir(d)) != NULL )
    {
        char path[SUBMIT_PATH];
        long long size;
        long long ns;
        int kind = 0;
        size_t n = strlen(entry->d_name);
        if( !(n > 2 && (strcmp(entry->d_name + n - 2, ".c") == 0 || strcmp(entry->d_name + n - 2, ".h") == 0)) )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( !submit_stat(path, &size, &ns, &kind) || kind != 1 )
            continue;
        if( ns > *newest )
        {
            *newest = ns;
            snprintf(name, name_size, "%s", path);
        }
    }
    closedir(d);
#endif
}

/* 0 (and the sentence) when `tool` is missing; says so when a source file of
 * the folders it is built from is newer than it, and goes on. */
static int
submit_tool_check(
    const char* tool,
    const char* what,
    const char* repo,
    const char* const* dirs)
{
    long long size;
    long long built;
    long long newest = 0;
    int kind = 0;
    char newest_name[SUBMIT_PATH] = "";

    if( !submit_stat(tool, &size, &built, &kind) || kind != 1 )
    {
        printf("maped-world-pair: %s is missing (%s): a Submit does not build the tools; build them with `make -C "
               "src %s` or open the revconfig again\n",
            tool, what, what);
        return 0;
    }
    if( !repo )
        return 1;
    for( int i = 0; dirs[i]; i++ )
    {
        char dir[SUBMIT_PATH];
        snprintf(dir, sizeof(dir), "%s/%s", repo, dirs[i]);
        submit_newest_in(dir, &newest, newest_name, sizeof(newest_name));
    }
    if( newest > built )
        printf("maped-world-pair: %s is older than %s: this Submit uses it as built (a Submit does not build the "
               "tools; `make -C src %s` does)\n",
            tool, newest_name, what);
    return 1;
}

/* ------------------------------------------------------------------ */
/* The removal of a failed build's folder                              */
/* ------------------------------------------------------------------ */

static void
submit_remove_tree(const char* path)
{
#ifdef _WIN32
    char pattern[SUBMIT_PATH];
    WIN32_FIND_DATAA found;
    HANDLE find;

    snprintf(pattern, sizeof(pattern), "%s/*", path);
    find = FindFirstFileExA(pattern, FindExInfoBasic, &found, FindExSearchNameMatch, NULL, 0);
    if( find != INVALID_HANDLE_VALUE )
    {
        do
        {
            char child[SUBMIT_PATH];
            if( strcmp(found.cFileName, ".") == 0 || strcmp(found.cFileName, "..") == 0 )
                continue;
            snprintf(child, sizeof(child), "%s/%s", path, found.cFileName);
            /* A junction or link is removed as itself, never followed. */
            if( (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                && !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) )
                submit_remove_tree(child);
            else if( found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
                RemoveDirectoryA(child);
            else
            {
                SetFileAttributesA(child, FILE_ATTRIBUTE_NORMAL);
                DeleteFileA(child);
            }
        } while( FindNextFileA(find, &found) );
        FindClose(find);
    }
    RemoveDirectoryA(path);
#else
    DIR* dir = opendir(path);
    struct dirent* entry;

    if( dir )
    {
        while( (entry = readdir(dir)) != NULL )
        {
            char child[SUBMIT_PATH];
            struct stat info;
            if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
                continue;
            snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
            if( lstat(child, &info) == 0 && S_ISDIR(info.st_mode) )
                submit_remove_tree(child);
            else
                unlink(child);
        }
        closedir(dir);
    }
    rmdir(path);
#endif
}

static int
submit_mkdirs(const char* path)
{
    char partial[SUBMIT_PATH];
    size_t const n = strlen(path);

    if( n >= sizeof(partial) )
        return 0;
    memcpy(partial, path, n + 1);
    for( size_t i = 1; i <= n; i++ )
    {
        if( partial[i] == '/' || partial[i] == '\0' )
        {
            char const saved = partial[i];
            partial[i] = '\0';
            /* "C:" is a drive, not a folder to make. */
            if( !(i == 2 && partial[1] == ':') && submit_kind(partial) != 2 )
            {
#ifdef _WIN32
                CreateDirectoryA(partial, NULL);
#else
                mkdir(partial, 0777);
#endif
            }
            partial[i] = saved;
        }
    }
    return submit_kind(path) == 2;
}

/* ------------------------------------------------------------------ */
/* The Submit                                                          */
/* ------------------------------------------------------------------ */

static double
submit_now(void)
{
#ifdef _WIN32
    LARGE_INTEGER count;
    LARGE_INTEGER frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return (double)count.QuadPart / (double)frequency.QuadPart;
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
#endif
}

static void
submit_usage(void)
{
    fprintf(stderr, "usage: torirspack submit --content DIR --world NAME --pair-out DIR [--pair-previous DIR]\n"
                    "                         --repo DIR --cache-base DIR [--session DIR] [--scripts DIR]\n"
                    "                         [--sscompile EXE] [--python EXE] [--seed DIR]\n");
}

int
TorirsPack_SubmitTool(
    int argc,
    char** argv)
{
    assert(argv);
    assert(argc >= 2);
    /* torirspack stamp-unchanged <stamp> [<the generator's arguments>...]:
     * exit 0 when the stamp holds for them (tools/test_unchanged_stamp.py
     * holds this check to python's). */
    if( strcmp(argv[1], "stamp-unchanged") == 0 && argc >= 3 )
        return TorirsPack_StampUnchanged(argv[2], argc - 3, (const char* const*)(argv + 3)) ? 0 : 1;
    /* torirspack reads-unchanged <state>.reads: the "no change" check of a
     * pair build's reads, alone (the same test holds it to the racy rule):
     * exit 0 when every file read is the same, 1 and the first that moved. */
    if( strcmp(argv[1], "reads-unchanged") == 0 && argc == 3 )
    {
        char why[1024];
        if( cp_prevbuild_reads_unchanged(argv[2], why, sizeof(why)) )
        {
            printf("unchanged\n");
            return 0;
        }
        printf("moved: %s\n", why);
        return 1;
    }
    /* torirspack world-args <content> <world> pack|scripts: what
     * `tools/revconfig_new.py make-args` prints (the same test holds them
     * equal for every world of a tree). */
    if( strcmp(argv[1], "world-args") == 0 && argc == 5 )
    {
        struct submit_world layout;
        char content[SUBMIT_PATH];
        char why[1024];
        snprintf(content, sizeof(content), "%s", argv[2]);
        submit_slashes(content);
        if( !submit_world_layout(content, argv[3], &layout, why, sizeof(why)) )
        {
            fprintf(stderr, "torirspack: %s\n", why);
            return 1;
        }
        if( strcmp(argv[4], "pack") == 0 )
        {
            printf("--wire %s", layout.rev);
            for( int r = 0; r < layout.root_count; r++ )
                printf(" --world-client %s", layout.roots[r]);
            if( strcmp(layout.wide, "none") != 0 )
                printf(" --wide %s", layout.wide);
            printf("\n");
            return 0;
        }
        printf("--pack %s/pack/%s --pack %s/configs/%s", content, layout.rev, content, layout.rev);
        for( int r = 0; r < layout.root_count; r++ )
            printf(" --pack %s/%s", content, layout.roots[r]);
        printf("\n");
        return 0;
    }
    fprintf(stderr, "usage: torirspack stamp-unchanged <stamp> [args...]\n"
                    "       torirspack reads-unchanged <state>.reads\n"
                    "       torirspack world-args <content> <world> pack|scripts\n");
    return 2;
}

/* A python generator under its --unchanged-stamp: skipped without starting
 * python when the stamp holds. Returns its status (0 when skipped). */
/* ---- the record blocks a changed file names ----------------------------------
 *
 * pack_revconfig_init.py writes the pack folder from the names of the
 * records (and the files) the tree holds: an edit inside a record block
 * names nothing new, and the folder it would write is the one there. Under a
 * trusted list (the development store's build) the generator is started only
 * when a listed file is new, gone, or names a different set of `[blocks]` than
 * when the generator last ran: `<session>/blocks.tsv` keeps, per file, the
 * hash of the block names it had then (order-free: the names are a set).
 */

static uint64_t
submit_block_names_hash(
    const char* path,
    int* out_found)
{
    FILE* f = fopen(path, "rb");
    char line[4096];
    uint64_t sum = 0;
    uint64_t count = 0;

    *out_found = f != NULL;
    if( !f )
        return 0;
    while( fgets(line, sizeof(line), f) )
    {
        char* end;
        uint64_t h = 1469598103934665603ull;

        if( line[0] != '[' || !(end = strchr(line, ']')) )
            continue;
        for( char* p = line + 1; p < end; p++ )
            h = (h ^ (uint8_t)*p) * 1099511628211ull;
        sum += h * 0x9E3779B97F4A7C15ull;
        count++;
    }
    fclose(f);
    return sum ^ (count * 0xC2B2AE3D27D4EB4Full);
}

/* A file whose blocks do not feed the pack folder: a script, a spawn list, a
 * square. */
static int
submit_blockless(const char* path)
{
    static const char* const tails[] = { ".rs2", ".spawn", ".jm2", ".jl2", NULL };
    size_t n = strlen(path);

    for( int i = 0; tails[i]; i++ )
    {
        size_t m = strlen(tails[i]);

        if( n >= m && strcmp(path + n - m, tails[i]) == 0 )
            return 1;
    }
    return 0;
}

/* blocks.tsv: `<hex hash> <path>` a line. */
static int
submit_blocks_recorded(
    const char* index,
    const char* path,
    uint64_t* out_hash)
{
    FILE* f = fopen(index, "rb");
    char line[4200];
    int found = 0;

    if( !f )
        return 0;
    while( !found && fgets(line, sizeof(line), f) )
    {
        unsigned long long h;
        int consumed = 0;

        line[strcspn(line, "\r\n")] = '\0';
        if( sscanf(line, "%llx %n", &h, &consumed) == 1 && consumed > 0 && strcmp(line + consumed, path) == 0 )
        {
            *out_hash = (uint64_t)h;
            found = 1;
        }
    }
    fclose(f);
    return found;
}

/* A world's map square file (maps/<world>/<sq>.jm2|.jl2|.filepack, or a file
 * of its folder maps/<world>/<sq>/): 1 with the square's name. */
static int
submit_square_of(
    const char* path,
    const char* world,
    char* out,
    size_t out_size)
{
    char head[256];
    const char* at;
    size_t n;

    snprintf(head, sizeof(head), "/maps/%s/", world);
    at = strstr(path, head);
    if( !at )
        return 0;
    at += strlen(head);
    n = strcspn(at, "./");
    if( n == 0 || n >= out_size || at[0] != 'm' )
        return 0;
    snprintf(out, out_size, "%.*s", (int)n, at);
    return 1;
}

/* 1 when the world's maps pack list names square `square` in the world's
 * own folder (what pack_revconfig_init writes for a square the world copied;
 * the editor writes the line itself when it makes the copy). */
static int
submit_square_listed(
    const char* content,
    const char* world,
    const char* square)
{
    char path[SUBMIT_PATH];
    char want[300];
    size_t length = 0;
    char* text;
    int listed;

    snprintf(path, sizeof(path), "%s/pack/%s/5_maps.pack", content, world);
    snprintf(want, sizeof(want), " %s file(\"%s/%s\")", square, world, square);
    text = submit_read_whole(path, &length);
    listed = text && strstr(text, want) != NULL;
    free(text);
    return listed;
}

/* 1 when no trusted-listed file can move what pack_revconfig_init writes. */
static int
submit_blocks_unchanged(
    const char* session,
    const char* content,
    const char* world)
{
    int count = 0;
    const char* const* paths = cp_prevbuild_trusted_paths(&count);
    char index[SUBMIT_PATH];
    char own_pack[SUBMIT_PATH];

    if( !paths || count == 0 )
        return 0;
    snprintf(index, sizeof(index), "%s/blocks.tsv", session);
    snprintf(own_pack, sizeof(own_pack), "/pack/%s/", world);
    for( int i = 0; i < count; i++ )
    {
        uint64_t before = 0;
        uint64_t now;
        int found;
        char square[128];

        /* Its own output (the editor writes a square's line itself). */
        if( strstr(paths[i], own_pack) )
            continue;
        /* A square of the world's: the folder writes its line when the
         * world copies it (and drops it when the copy goes). */
        if( submit_square_of(paths[i], world, square, sizeof(square)) )
        {
            int present = submit_kind(paths[i]) != 0;

            if( present != submit_square_listed(content, world, square) )
            {
                printf("maped-world-pair: %s: the maps pack list does not say so yet\n", paths[i]);
                return 0;
            }
            continue;
        }
        if( submit_blockless(paths[i]) )
        {
            if( submit_kind(paths[i]) != 1 )
                return 0; /* made or removed */
            continue;
        }
        now = submit_block_names_hash(paths[i], &found);
        /* Not recorded since the generator last ran: the record index the
         * service holds says what blocks the file had. */
        if( found && !submit_blocks_recorded(index, paths[i], &before) &&
            !cp_records_held_names_hash(paths[i], &before) )
            return 0;
        if( !found || before != now )
            return 0;
    }
    return 1;
}

/* After the generator ran: the listed files' block names, as they are now. */
static void
submit_blocks_record(const char* session)
{
    int count = 0;
    const char* const* paths = cp_prevbuild_trusted_paths(&count);
    char index[SUBMIT_PATH];
    char fresh[SUBMIT_PATH + 8];
    FILE* in;
    FILE* out;
    char line[4200];

    if( !paths || count == 0 )
        return;
    snprintf(index, sizeof(index), "%s/blocks.tsv", session);
    snprintf(fresh, sizeof(fresh), "%s.new", index);
    out = fopen(fresh, "wb");
    if( !out )
        return;
    in = fopen(index, "rb");
    while( in && fgets(line, sizeof(line), in) )
    {
        int listed = 0;
        char* space = strchr(line, ' ');

        line[strcspn(line, "\r\n")] = '\0';
        for( int i = 0; space && i < count && !listed; i++ )
            listed = strcmp(space + 1, paths[i]) == 0;
        if( !listed )
            fprintf(out, "%s\n", line);
    }
    if( in )
        fclose(in);
    for( int i = 0; i < count; i++ )
    {
        int found;
        uint64_t h;

        if( submit_blockless(paths[i]) )
            continue;
        h = submit_block_names_hash(paths[i], &found);
        if( found )
            fprintf(out, "%016llx %s\n", (unsigned long long)h, paths[i]);
    }
    fclose(out);
    remove(index);
    rename(fresh, index);
}

static int
submit_generator(
    const char* python,
    const char* repo,
    const char* script,
    const struct submit_argv* args,
    const char* stamp,
    const char* log,
    const char* tool,
    int* skipped)
{
    struct submit_argv run;
    char path[SUBMIT_PATH];
    int rc;

    *skipped = 0;
    if( TorirsPack_StampUnchanged(stamp, args->n, (const char* const*)args->v) )
    {
        *skipped = 1;
        if( log )
        {
            FILE* file = fopen(log, "wb");
            if( file )
            {
                fprintf(file, "%s: nothing it reads moved since %s: left as it is\n", tool, stamp);
                fclose(file);
            }
        }
        return 0;
    }
    memset(&run, 0, sizeof(run));
    av_add(&run, python);
    snprintf(path, sizeof(path), "%s/tools/%s", repo, script);
    av_add(&run, path);
    for( int i = 0; i < args->n; i++ )
        av_add(&run, args->v[i]);
    av_add(&run, "--unchanged-stamp");
    av_add(&run, stamp);
    rc = submit_run(&run, log);
    if( rc < 0 )
        printf("maped-world-pair: cannot start %s (for %s)\n", python, script);
    av_free(&run);
    return rc < 0 ? 1 : rc;
}

/* Now, ns since the epoch (the stamps' clock). */
static long long
submit_now_ns(void)
{
#ifdef _WIN32
    FILETIME now;
    unsigned long long ticks;
    GetSystemTimeAsFileTime(&now);
    ticks = ((unsigned long long)now.dwHighDateTime << 32) | now.dwLowDateTime;
    return ((long long)ticks - 116444736000000000LL) * 100;
#else
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (long long)now.tv_sec * 1000000000LL + now.tv_nsec;
#endif
}

static int
submit_copy_file(
    const char* from,
    const char* to)
{
    size_t length = 0;
    char* text = submit_read_whole(from, &length);
    FILE* out;
    int ok;

    if( !text )
        return 0;
    out = fopen(to, "wb");
    ok = out && fwrite(text, 1, length, out) == length;
    if( out && fclose(out) != 0 )
        ok = 0;
    free(text);
    return ok;
}

/* The driver's own stamp: the tools and the scripts list, under the
 * arguments that name the world (`<pair>/submit/submit.stamp`). */
static void
submit_own_argv(
    const char* content,
    const char* world,
    const char* repo,
    const char* cache_base,
    const char* const** out_argv,
    int* out_argc)
{
    static const char* v[5];
    v[0] = "torirspack-submit";
    v[1] = content;
    v[2] = world;
    v[3] = repo;
    v[4] = cache_base;
    *out_argv = v;
    *out_argc = 5;
}

struct submit_inputs_check
{
    const struct TorirsPackInputsStat* stat;
    const char* content;
    const char* scripts;
    uint8_t* moved;
};

static void
submit_inputs_one(
    void* user,
    int i)
{
    struct submit_inputs_check* check = user;
    const char* path = TorirsPackInputsStat_Path(check->stat, i);
    size_t const n = strlen(check->scripts);

    long long stated_size;
    long long stated_mtime;
    char whole[SUBMIT_PATH];
    int found = 0;
    int64_t size = 0;
    int64_t mtime = 0;

    /* The compile's outputs (its blobs, rewritten by every compile, so
     * always racy here): the compile's own stamp says their sources did not
     * move, and a compile of the same sources writes the same blobs. */
    if( strncmp(path, check->scripts, n) == 0 && (path[n] == '/' || path[n] == '\\') )
        return;
    /* TorirsPackInputsStat_Holds, answered from the folders' listings
     * (cp_files_prefetch) on Windows instead of two calls per input. */
    TorirsPackInputsStat_Stated(check->stat, i, &stated_size, &stated_mtime);
    if( stated_mtime < 0 || stated_mtime + TORIRS_PACK_INPUTS_RACY_NS >= check->stat->built )
    {
        check->moved[i] = 1;
        return;
    }
    if( path[0] == '/' || (path[0] && path[1] == ':') )
        snprintf(whole, sizeof(whole), "%s", path);
    else
        snprintf(whole, sizeof(whole), "%s/%s", check->content, path);
    cp_file_now(whole, &found, &size, &mtime);
    check->moved[i] = !(found == 1 && size == stated_size && mtime == stated_mtime);
}

/*
 * "No change": every step of a Submit would read what it read for the
 * previous good generation `previous`, under the racy rule: the driver's own
 * stamp (the tools, the scripts list), the scripts' compile's stamp, both
 * generators' stamps (each kept in `<previous>/submit/` by the build that
 * made it, so they are that generation's, not a later failed Submit's), every
 * file and folder the pair build read (`pack.state.reads`) and every input
 * its server output's inputs.stat vouches for. 1 when all hold; else 0 and
 * the first that moved in `why`.
 */
static int
submit_nothing_moved(
    const char* previous,
    const char* content,
    const char* world,
    const char* repo,
    const char* cache_base,
    const struct submit_argv* ssc,
    const struct submit_argv* wm,
    const struct submit_argv* pk,
    const char* scripts,
    char* why,
    size_t why_size)
{
    char path[SUBMIT_PATH];
    const char* const* own;
    int own_count;
    double mark = submit_now();
    int const times = getenv("TORIRSPACK_REUSE_WHY") != NULL;

    why[0] = '\0';
    submit_own_argv(content, world, repo, cache_base, &own, &own_count);
    snprintf(path, sizeof(path), "%s/submit/submit.stamp", previous);
    if( !TorirsPack_StampUnchanged(path, own_count, own) )
    {
        snprintf(why, why_size, "the tools or the scripts list moved");
        return 0;
    }
    /* The compile's: its arguments but the compiler and the stamp flag. */
    snprintf(path, sizeof(path), "%s/submit/sscompile.stamp", previous);
    if( !TorirsPack_StampUnchanged(path, ssc->n - 3, (const char* const*)ssc->v + 1) )
    {
        snprintf(why, why_size, "a script or a table the compile reads moved");
        return 0;
    }
    /* No world map step (a labelled revision): no stamp of it to ask. */
    snprintf(path, sizeof(path), "%s/submit/worldmap_regen.stamp", previous);
    if( wm->n > 0 && !TorirsPack_StampUnchanged(path, wm->n, (const char* const*)wm->v) )
    {
        snprintf(why, why_size, "the world map's inputs moved");
        return 0;
    }
    snprintf(path, sizeof(path), "%s/submit/pack-revconfig.stamp", previous);
    if( !TorirsPack_StampUnchanged(path, pk->n, (const char* const*)pk->v) )
    {
        snprintf(why, why_size, "the pack folder's inputs moved");
        return 0;
    }
    if( times )
        printf("maped-world-pair: the stamps checked in %.3f s\n", submit_now() - mark);
    mark = submit_now();
    snprintf(path, sizeof(path), "%s/pack.state.reads", previous);
    if( !cp_prevbuild_reads_unchanged(path, why, why_size) )
        return 0;
    if( times )
        printf("maped-world-pair: the pair build's reads checked in %.3f s\n", submit_now() - mark);
    mark = submit_now();
    {
        struct TorirsPackInputsStat stat;
        struct submit_inputs_check check;
        int moved = 0;

        snprintf(path, sizeof(path), "%s/server", previous);
        TorirsPackInputsStat_Load(&stat, path);
        if( !stat.present || stat.count == 0 )
        {
            TorirsPackInputsStat_Free(&stat);
            snprintf(why, why_size, "its server output vouches for no input");
            return 0;
        }
        check.stat = &stat;
        check.content = content;
        check.scripts = scripts;
        check.moved = calloc((size_t)stat.count, 1);
        assert(check.moved);
        {
            /* Each input's folder listed once, side by side (Windows). */
            char** paths = malloc((size_t)stat.count * sizeof(*paths));
            assert(paths);
            for( int i = 0; i < stat.count; i++ )
            {
                const char* p = TorirsPackInputsStat_Path(&stat, i);
                char whole[SUBMIT_PATH];
                if( p[0] == '/' || (p[0] && p[1] == ':') )
                    snprintf(whole, sizeof(whole), "%s", p);
                else
                    snprintf(whole, sizeof(whole), "%s/%s", content, p);
                paths[i] = strdup(whole);
                assert(paths[i]);
            }
            cp_files_prefetch((const char* const*)paths, stat.count);
            for( int i = 0; i < stat.count; i++ )
                free(paths[i]);
            free(paths);
        }
        cp_parallel_for(stat.count, submit_inputs_one, &check);
        for( int i = 0; i < stat.count && !moved; i++ )
        {
            moved = check.moved[i];
            if( moved )
                snprintf(why, why_size, "an input of the server output moved: %s",
                    TorirsPackInputsStat_Path(&stat, i));
        }
        free(check.moved);
        TorirsPackInputsStat_Free(&stat);
        if( moved )
            return 0;
    }
    if( times )
        printf("maped-world-pair: the server output's inputs checked in %.3f s\n", submit_now() - mark);
    return 1;
}

/* After a good build: the stamps it ran under, kept in the new generation
 * (`<pair>/submit/`) for the next Submit's "no change". */
static void
submit_keep_stamps(
    const char* pair_out,
    const char* session,
    const char* content,
    const char* world,
    const char* repo,
    const char* cache_base,
    const char* sscompile,
    const char* self,
    const char* sources,
    long long began)
{
    static const char* const names[] = { "sscompile.stamp", "worldmap_regen.stamp", "pack-revconfig.stamp" };
    char dir[SUBMIT_PATH];
    char from[SUBMIT_PATH];
    char to[SUBMIT_PATH];
    const char* const* own;
    int own_count;
    FILE* out;

    snprintf(dir, sizeof(dir), "%s/submit", pair_out);
    if( !submit_mkdirs(dir) )
        return;
    for( size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++ )
    {
        snprintf(from, sizeof(from), "%s/%s", session, names[i]);
        snprintf(to, sizeof(to), "%s/%s", dir, names[i]);
        submit_copy_file(from, to);
    }
    submit_own_argv(content, world, repo, cache_base, &own, &own_count);
    snprintf(to, sizeof(to), "%s/submit.stamp", dir);
    out = fopen(to, "wb");
    if( !out )
        return;
    fprintf(out, "%s %lld ", SUBMIT_STAMP_HEADER, began);
    for( int i = 0; i < own_count; i++ )
        fprintf(out, "%s%s", i ? "\x1f" : "", own[i]);
    fprintf(out, "\n");
    {
        const char* const files[] = { sscompile, self, sources };
        for( size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++ )
        {
            long long size;
            long long mtime;
            int kind = 0;
            if( submit_stat(files[i], &size, &mtime, &kind) )
                fprintf(out, "F %lld %lld %s\n", size, mtime, files[i]);
            else
                fprintf(out, "F -1 0 %s\n", files[i]);
        }
    }
    fclose(out);
}

/* ---- the resident compiler (the build service's) ------------------------------
 *
 * `torirspack serve` keeps the script compiler open (src/serverscript/
 * ssc_service.h): a Submit compiles the listed files in this process, writes
 * the outputs that moved into the scripts folder (the blobs of the scripts
 * that changed, scripts.info, script.dbg, scripts.pack and pack.manifest when
 * they changed), and tells the build which script ids moved, so the scripts
 * index packs those and inherits the rest. Opened once with the service; its
 * state is saved with the service's snapshots and at its close.
 */
static struct
{
    struct SSC_Service* handle;
    char key[SUBMIT_PATH * 2];
    char scripts[SUBMIT_PATH];
    /* The outputs on disk are the handle's build (a build since its open
     * wrote what moved; an open that compiled anything wrote them whole). */
    int outputs_current;
    /* The last build's moved scripts, for the pack build (ids ascending). */
    int32_t* moved;
    int moved_count;
    int moved_known;
    /* The compiler moved something no pack build has packed yet (its open,
     * or a Submit whose build failed after the compile): for the next one
     * every script may have moved, and every manifest group is handed over. */
    int open_unpacked;
    /* Every unit's manifest rows and the head group (the generation's
     * scripts manifest index, devstore_scripts.h), kept as the compiler's
     * answers move them; the last build's answer (borrowed: valid until the
     * next compile), which a publish hands over; and whether the next
     * publish hands over every group (the first, or after an open). */
    int unit_count;
    int unit_capacity;
    struct DevStore_ScriptsUnit* units;
    char* head;
    size_t head_length;
    const struct SSC_ServiceResult* last;
    int publish_all;
} g_ssc;

static int
submit_unit_compare(
    const void* a,
    const void* b)
{
    return strcmp(((const struct DevStore_ScriptsUnit*)a)->path, ((const struct DevStore_ScriptsUnit*)b)->path);
}

static void
submit_units_free(void)
{
    for( int i = 0; i < g_ssc.unit_count; i++ )
    {
        free((char*)g_ssc.units[i].path);
        free((char*)g_ssc.units[i].text);
    }
    free(g_ssc.units);
    free(g_ssc.head);
    g_ssc.units = NULL;
    g_ssc.unit_count = 0;
    g_ssc.unit_capacity = 0;
    g_ssc.head = NULL;
    g_ssc.head_length = 0;
}

static char*
submit_dup_bytes(
    const char* text,
    size_t length)
{
    char* copy = malloc(length + 1);

    assert(copy);
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

/* The compiler's answer into the kept rows: a complete one (an open's) is
 * every unit; a build's is what moved. */
static void
submit_units_apply(const struct SSC_ServiceResult* result)
{
    if( result->complete )
        submit_units_free();
    if( result->complete || result->head_changed )
    {
        free(g_ssc.head);
        g_ssc.head = submit_dup_bytes(result->head_text, result->head_length);
        g_ssc.head_length = result->head_length;
    }
    for( int i = 0; i < result->unit_count; i++ )
    {
        const struct SSC_ServiceUnitRows* rows = &result->units[i];
        struct DevStore_ScriptsUnit key;
        struct DevStore_ScriptsUnit* at;

        key.path = rows->path;
        at = g_ssc.unit_count ? bsearch(&key, g_ssc.units, (size_t)g_ssc.unit_count, sizeof(key),
                                        submit_unit_compare)
                              : NULL;
        if( at && !rows->text )
        {
            size_t k = (size_t)(at - g_ssc.units);

            free((char*)at->path);
            free((char*)at->text);
            memmove(at, at + 1, ((size_t)g_ssc.unit_count - k - 1) * sizeof(*at));
            g_ssc.unit_count--;
            continue;
        }
        if( !rows->text )
            continue;
        if( at )
        {
            free((char*)at->text);
            at->text = submit_dup_bytes(rows->text, rows->length);
            at->length = rows->length;
            continue;
        }
        if( g_ssc.unit_count == g_ssc.unit_capacity )
        {
            g_ssc.unit_capacity = g_ssc.unit_capacity ? g_ssc.unit_capacity * 2 : 4096;
            g_ssc.units = realloc(g_ssc.units, (size_t)g_ssc.unit_capacity * sizeof(*g_ssc.units));
            assert(g_ssc.units);
        }
        g_ssc.units[g_ssc.unit_count].path = submit_dup_bytes(rows->path, strlen(rows->path));
        g_ssc.units[g_ssc.unit_count].text = submit_dup_bytes(rows->text, rows->length);
        g_ssc.units[g_ssc.unit_count].length = rows->length;
        g_ssc.unit_count++;
        /* Kept in path order: an added unit sorts in (a rare event). */
        qsort(g_ssc.units, (size_t)g_ssc.unit_count, sizeof(*g_ssc.units), submit_unit_compare);
    }
}

static int
submit_write_bytes(
    const char* path,
    const void* bytes,
    size_t size)
{
    char fresh[SUBMIT_PATH + 8];
    FILE* out;
    int ok;

    snprintf(fresh, sizeof(fresh), "%s.new", path);
    out = fopen(fresh, "wb");
    ok = out && (size == 0 || fwrite(bytes, 1, size, out) == size);
    if( out && fclose(out) != 0 )
        ok = 0;
    if( ok )
    {
        remove(path);
        ok = rename(fresh, path) == 0;
    }
    if( !ok )
        remove(fresh);
    return ok;
}

/* The handle's build into the scripts folder, what `result` says moved. */
static int
submit_compiler_write(
    const struct SSC_ServiceResult* result)
{
    char path[SUBMIT_PATH + 64];
    int ok = 1;

    for( int i = 0; ok && i < result->changed_count; i++ )
    {
        snprintf(path, sizeof(path), "%s/blobs/%d", g_ssc.scripts, (int)result->changed[i].id);
        ok = submit_write_bytes(path, result->changed[i].bytes, result->changed[i].length);
    }
    for( int i = 0; ok && i < result->removed_count; i++ )
    {
        snprintf(path, sizeof(path), "%s/blobs/%d", g_ssc.scripts, (int)result->removed[i].id);
        remove(path);
    }
    if( ok && result->info_changed )
    {
        uint8_t info[8];
        uint32_t count = (uint32_t)result->entry_count;
        uint32_t version = (uint32_t)result->compiler_version;

        info[0] = (uint8_t)(count >> 24);
        info[1] = (uint8_t)(count >> 16);
        info[2] = (uint8_t)(count >> 8);
        info[3] = (uint8_t)count;
        info[4] = (uint8_t)(version >> 24);
        info[5] = (uint8_t)(version >> 16);
        info[6] = (uint8_t)(version >> 8);
        info[7] = (uint8_t)version;
        snprintf(path, sizeof(path), "%s/scripts.info", g_ssc.scripts);
        ok = submit_write_bytes(path, info, sizeof(info));
    }
    if( ok && result->dbg_changed )
    {
        size_t length = 0;
        char* text = SSC_ServiceDbgText(g_ssc.handle, &length);

        snprintf(path, sizeof(path), "%s/script.dbg", g_ssc.scripts);
        ok = submit_write_bytes(path, text, length);
        free(text);
    }
    if( ok && (result->changed_count || result->removed_count) )
    {
        size_t length = 0;
        char* text = SSC_ServiceScriptsPackText(g_ssc.handle, &length);
        size_t old_length = 0;
        char* old;

        /* scripts.pack is a layout file: rewritten only when a script came
         * or went, so the build keeps its layout otherwise. */
        snprintf(path, sizeof(path), "%s/scripts.pack", g_ssc.scripts);
        old = submit_read_whole(path, &old_length);
        if( !old || old_length != length || memcmp(old, text, length) != 0 )
            ok = submit_write_bytes(path, text, length);
        free(old);
        free(text);
    }
    if( ok && (result->unit_count || result->head_changed) )
    {
        size_t length = 0;
        char* text = SSC_ServiceManifestText(g_ssc.handle, &length);

        snprintf(path, sizeof(path), "%s/pack.manifest", g_ssc.scripts);
        ok = submit_write_bytes(path, text, length);
        free(text);
    }
    return ok;
}

static void
submit_compiler_say(const struct SSC_ServiceResult* result)
{
    if( result->diagnostics_length )
        fwrite(result->diagnostics, 1, result->diagnostics_length, stdout);
    for( int i = 0; i < result->dependent_count; i++ )
        printf("maped-world-pair: compiled as well: %s (%s)\n", result->dependents[i].path,
            result->dependents[i].why);
}

void
TorirsPack_SubmitCompilerClose(int save)
{
    char why[512] = "";

    if( !g_ssc.handle )
        return;
    if( save && !SSC_ServiceSave(g_ssc.handle, 0, why, sizeof(why)) )
        printf("maped-world-pair: the compiler's state was not saved: %s\n", why);
    SSC_ServiceClose(g_ssc.handle);
    free(g_ssc.moved);
    submit_units_free();
    memset(&g_ssc, 0, sizeof(g_ssc));
}

void
TorirsPack_SubmitCompilerSave(void)
{
    char why[512] = "";

    if( g_ssc.handle && !SSC_ServiceSave(g_ssc.handle, 0, why, sizeof(why)) )
        printf("maped-world-pair: the compiler's state was not saved: %s\n", why);
}

/* ---- what a generator wrote, for the trusted list ----------------------------
 *
 * The generators (pack_revconfig_init.py, worldmap_regen.py) write files of
 * the content tree that no request lists: the pack folder a world's first
 * copy of a square adds a line to, a square's world map geography. Under a
 * trusted list the build would take them as unchanged, so their folders are
 * listed before and after a generator runs, and every file that came, went or
 * moved joins the trusted list.
 */
struct submit_listing
{
    int count;
    int capacity;
    char** paths;
    long long* sizes;
    long long* mtimes;
};

static void
submit_listing_walk(
    const char* dir,
    struct submit_listing* out)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;

    if( !handle )
        return;
    while( (entry = readdir(handle)) != NULL )
    {
        char path[SUBMIT_PATH];
        long long size = 0;
        long long mtime = 0;
        int kind = 0;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( !submit_stat(path, &size, &mtime, &kind) )
            continue;
        if( kind == 2 )
        {
            submit_listing_walk(path, out);
            continue;
        }
        if( out->count == out->capacity )
        {
            out->capacity = out->capacity ? out->capacity * 2 : 64;
            out->paths = realloc(out->paths, (size_t)out->capacity * sizeof(*out->paths));
            out->sizes = realloc(out->sizes, (size_t)out->capacity * sizeof(*out->sizes));
            out->mtimes = realloc(out->mtimes, (size_t)out->capacity * sizeof(*out->mtimes));
            assert(out->paths);
            assert(out->sizes);
            assert(out->mtimes);
        }
        out->paths[out->count] = strdup(path);
        assert(out->paths[out->count]);
        out->sizes[out->count] = size;
        out->mtimes[out->count] = mtime;
        out->count++;
    }
    closedir(handle);
}

static void
submit_listing_free(struct submit_listing* l)
{
    for( int i = 0; i < l->count; i++ )
        free(l->paths[i]);
    free(l->paths);
    free(l->sizes);
    free(l->mtimes);
    memset(l, 0, sizeof(*l));
}

static int
submit_listing_find(
    const struct submit_listing* l,
    const char* path)
{
    for( int i = 0; i < l->count; i++ )
    {
        if( strcmp(l->paths[i], path) == 0 )
            return i;
    }
    return -1;
}

/* The files of `dirs` that moved since `before` (a listing of them), into
 * the trusted list; `before` is freed. */
static void
submit_listing_trust_moved(
    struct submit_listing* before,
    const char* const* dirs,
    int dir_count,
    const char* tool)
{
    struct submit_listing after;
    const char* const* listed;
    int listed_count = 0;
    char** paths;
    int count = 0;

    memset(&after, 0, sizeof(after));
    for( int d = 0; d < dir_count; d++ )
        submit_listing_walk(dirs[d], &after);
    listed = cp_prevbuild_trusted_paths(&listed_count);
    paths = malloc(((size_t)listed_count + (size_t)after.count + (size_t)before->count + 1) * sizeof(char*));
    assert(paths);
    for( int i = 0; i < listed_count; i++ )
        paths[count++] = (char*)listed[i];
    for( int i = 0; i < after.count; i++ )
    {
        int at = submit_listing_find(before, after.paths[i]);

        if( at < 0 || before->sizes[at] != after.sizes[i] || before->mtimes[at] != after.mtimes[i] )
        {
            paths[count++] = after.paths[i];
            printf("maped-world-pair: %s wrote %s: listed for the build\n", tool, after.paths[i]);
        }
    }
    for( int i = 0; i < before->count; i++ )
    {
        if( submit_listing_find(&after, before->paths[i]) < 0 )
        {
            paths[count++] = before->paths[i];
            printf("maped-world-pair: %s removed %s: listed for the build\n", tool, before->paths[i]);
        }
    }
    if( count > listed_count )
    {
        /* cp_prevbuild_trust_changed copies the paths, and replaces the
         * list the first listed_count of them point into: copied first. */
        for( int i = 0; i < listed_count; i++ )
        {
            paths[i] = strdup(paths[i]);
            assert(paths[i]);
        }
        cp_prevbuild_trust_changed((const char* const*)paths, count);
        for( int i = 0; i < listed_count; i++ )
            free(paths[i]);
    }
    free(paths);
    submit_listing_free(&after);
    submit_listing_free(before);
}

static int submit_compile_resident(const char* content, const char* sources, const char* scripts, const char* rev,
    const struct submit_world* layout, const char* sscompile, const char* self, const char* const* listed,
    int listed_count, int catch_up, int* out_moved);

int
TorirsPack_SubmitCompilerOpen(
    const char* content,
    const char* world,
    const char* scripts,
    const char* sscompile,
    const char* self)
{
    struct submit_world layout;
    char sources[SUBMIT_PATH];
    char why[1024];
    int moved = 0;

    if( !submit_world_layout(content, world, &layout, why, sizeof(why)) )
        return 0;
    snprintf(sources, sizeof(sources), "%s/pack/%s/script.packsources", content, world);
    if( !submit_mkdirs(scripts) )
        return 0;
    return submit_compile_resident(content, sources, scripts, layout.rev, &layout, sscompile, self, NULL, 0, 0,
               &moved) == 0;
}

/* ---- the scripts manifest into a generation (index 35) ---------------------------- */

struct submit_publish
{
    struct DevStore_Writer* writer;
    struct DevStore_Delta* delta;
    /* The index's entries: id -> name hash, crc, version (a group's crc
     * over its container, the 2-byte trailer aside), present. */
    int capacity;
    int32_t* names;
    int32_t* crcs;
    uint8_t* present;
    uint8_t* touched;
    int moved;
};

static int
submit_publish_id(
    struct submit_publish* p,
    int32_t name_hash,
    int make)
{
    for( int id = 0; id < p->capacity; id++ )
    {
        if( p->present[id] && p->names[id] == name_hash )
            return id;
    }
    if( !make )
        return -1;
    for( int id = 0;; id++ )
    {
        if( id == p->capacity )
        {
            p->capacity = p->capacity ? p->capacity * 2 : 4096;
            p->names = realloc(p->names, (size_t)p->capacity * sizeof(*p->names));
            p->crcs = realloc(p->crcs, (size_t)p->capacity * sizeof(*p->crcs));
            p->present = realloc(p->present, (size_t)p->capacity);
            p->touched = realloc(p->touched, (size_t)p->capacity);
            assert(p->names);
            assert(p->crcs);
            assert(p->present);
            assert(p->touched);
            memset(p->present + id, 0, (size_t)(p->capacity - id));
            memset(p->touched + id, 0, (size_t)(p->capacity - id));
        }
        if( !p->present[id] )
        {
            p->present[id] = 1;
            p->names[id] = name_hash;
            return id;
        }
    }
}

static void
submit_publish_delta(
    struct submit_publish* p,
    int id,
    char change)
{
    struct DevStore_Delta* d = p->delta;

    d->server_groups = realloc(d->server_groups, (size_t)(d->server_group_count + 1) * sizeof(*d->server_groups));
    assert(d->server_groups);
    d->server_groups[d->server_group_count].index = DEVSTORE_SCRIPTS_MANIFEST_INDEX;
    d->server_groups[d->server_group_count].group = id;
    d->server_groups[d->server_group_count].change = change;
    d->server_group_count++;
    p->moved++;
}

static int
submit_publish_put(
    void* context,
    int32_t name_hash,
    const uint8_t* bytes,
    size_t size)
{
    struct submit_publish* p = context;
    int id = submit_publish_id(p, name_hash, 1);
    char change = 0;

    if( !DevStore_WriterPut(p->writer, DEVSTORE_HALF_SERVER, DEVSTORE_SCRIPTS_MANIFEST_INDEX, (uint32_t)id, bytes,
                            (uint32_t)size, &change) )
        return 0;
    p->crcs[id] = (int32_t)RSCache_Crc32Buffer(bytes, (int)size - 2);
    p->touched[id] = 1;
    if( change )
        submit_publish_delta(p, id, change);
    return 1;
}

static int
submit_publish_remove(
    void* context,
    int32_t name_hash)
{
    struct submit_publish* p = context;
    int id = submit_publish_id(p, name_hash, 0);
    char change = 0;

    if( id < 0 )
        return 1;
    if( !DevStore_WriterRemove(p->writer, DEVSTORE_HALF_SERVER, DEVSTORE_SCRIPTS_MANIFEST_INDEX, (uint32_t)id,
                               &change) )
        return 0;
    p->present[id] = 0;
    if( change )
        submit_publish_delta(p, id, change);
    return 1;
}

static int
submit_delta_group_order(
    const void* a,
    const void* b)
{
    const struct DevStore_DeltaGroup* x = a;
    const struct DevStore_DeltaGroup* y = b;

    if( x->index != y->index )
        return x->index < y->index ? -1 : 1;
    return x->group < y->group ? -1 : x->group > y->group;
}

int
TorirsPack_SubmitScriptsPublish(
    struct DevStore_Writer* writer,
    struct DevStore_Delta* delta,
    char* why,
    size_t why_size)
{
    struct submit_publish p;
    uint8_t* raw = NULL;
    uint32_t raw_size = 0;
    struct RSCache_ReferenceTable* before = NULL;
    int all = g_ssc.publish_all;
    int first_new = delta->server_group_count;
    int ok;

    assert(writer);
    assert(delta);
    if( !g_ssc.handle || (!all && !g_ssc.last) )
        return 1;
    memset(&p, 0, sizeof(p));
    p.writer = writer;
    p.delta = delta;
    /* The parent's index: each name keeps its id. */
    if( DevStore_WriterGet(writer, DEVSTORE_HALF_SERVER, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID,
                           DEVSTORE_SCRIPTS_MANIFEST_INDEX, &raw, &raw_size) == 1 )
    {
        uint32_t payload_size = 0;
        uint8_t* payload = cp_exact_container_payload(raw, raw_size, &payload_size);

        before = payload ? RSCache_ReferenceTableNewDecode((char*)payload, (int)payload_size) : NULL;
        free(payload);
    }
    free(raw);
    if( !before )
        all = 1;
    for( int k = 0; before && k < before->id_count; k++ )
    {
        int id = before->ids[k];

        while( id >= p.capacity )
        {
            int old = p.capacity;

            p.capacity = p.capacity ? p.capacity * 2 : 4096;
            p.names = realloc(p.names, (size_t)p.capacity * sizeof(*p.names));
            p.crcs = realloc(p.crcs, (size_t)p.capacity * sizeof(*p.crcs));
            p.present = realloc(p.present, (size_t)p.capacity);
            p.touched = realloc(p.touched, (size_t)p.capacity);
            assert(p.names);
            assert(p.crcs);
            assert(p.present);
            assert(p.touched);
            memset(p.present + old, 0, (size_t)(p.capacity - old));
            memset(p.touched + old, 0, (size_t)(p.capacity - old));
        }
        p.present[id] = 1;
        p.names[id] = RSCache_ReferenceTableIdentifier(before, id);
        p.crcs[id] = RSCache_ReferenceTableCrc(before, id);
    }
    RSCache_ReferenceTableFree(before);
    if( all )
        ok = DevStore_ScriptsManifestPublish(g_ssc.head, g_ssc.head_length, g_ssc.units, g_ssc.unit_count, 1,
                                             submit_publish_put, submit_publish_remove, &p);
    else
    {
        const struct SSC_ServiceResult* r = g_ssc.last;

        ok = DevStore_ScriptsManifestPublish(r->head_changed ? r->head_text : NULL, r->head_length,
                                             (const struct DevStore_ScriptsUnit*)r->units, r->unit_count, 1,
                                             submit_publish_put, submit_publish_remove, &p);
    }
    /* Every group: the units that are no more go. */
    for( int id = 0; ok && all && id < p.capacity; id++ )
    {
        if( p.present[id] && !p.touched[id] )
            ok = submit_publish_remove(&p, p.names[id]);
    }
    if( ok && p.moved )
    {
        /* The index's reference table, as PackBuild states one: named, one
         * file a group, the groups' versions 1. */
        struct RSCache_ReferenceTable* table = calloc(1, sizeof(*table));
        int count = 0;
        int highest = -1;

        assert(table);
        for( int id = 0; id < p.capacity; id++ )
        {
            if( p.present[id] )
            {
                count++;
                highest = id;
            }
        }
        table->format = 7;
        table->version = 1;
        table->flags = RSCACHE_REFTABLE_FLAG_IDENTIFIERS;
        table->ids = malloc(((size_t)count + 1) * sizeof(*table->ids));
        table->archive_count = highest + 1;
        table->archives = calloc((size_t)table->archive_count + 1, sizeof(*table->archives));
        assert(table->ids);
        assert(table->archives);
        for( int id = 0; id <= highest; id++ )
        {
            struct RSCache_ReferenceTableArchive* a = &table->archives[id];

            if( !p.present[id] )
                continue;
            RSCache_ReferenceTableSetHasArchive(table, id, true);
            a->crc = p.crcs[id];
            a->version = 1;
            a->children.count = 1;
            a->children.files = calloc(1, sizeof(*a->children.files));
            a->children.name_hashes = calloc(1, sizeof(int));
            assert(a->children.files);
            assert(a->children.name_hashes);
            RSCache_ReferenceTableSetIdentifier(table, id, p.names[id]);
            table->ids[table->id_count++] = id;
        }
        {
            uint32_t bound = RSCache_ReferenceTableEncodeBound(table);
            uint8_t* encoded = malloc((size_t)bound + 1);
            uint32_t encoded_size;
            uint32_t cbound;
            uint8_t* container;
            uint32_t container_size;
            char change = 0;

            assert(encoded);
            encoded_size = RSCache_ReferenceTableEncode(table, encoded, bound);
            assert(encoded_size > 0);
            cbound = RSCache_ArchiveEncodeBound(encoded_size, RSCACHE_ARCHIVE_COMPRESSION_NONE);
            container = malloc((size_t)cbound + 1);
            assert(container);
            container_size =
                RSCache_ArchiveEncode(container, cbound, encoded, encoded_size, RSCACHE_ARCHIVE_COMPRESSION_NONE, NULL);
            assert(container_size > 0);
            ok = DevStore_WriterPut(writer, DEVSTORE_HALF_SERVER, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID,
                                    DEVSTORE_SCRIPTS_MANIFEST_INDEX, container, container_size, &change);
            free(container);
            free(encoded);
        }
        RSCache_ReferenceTableFree(table);
    }
    if( ok && delta->server_group_count > first_new )
        qsort(delta->server_groups, (size_t)delta->server_group_count, sizeof(*delta->server_groups),
              submit_delta_group_order);
    free(p.names);
    free(p.crcs);
    free(p.present);
    free(p.touched);
    if( !ok )
        snprintf(why, why_size, "the scripts manifest did not go into the generation");
    else
    {
        g_ssc.publish_all = 0;
        if( p.moved )
            printf("maped-world-pair: the scripts manifest: %d group(s) of index %d%s\n", p.moved,
                DEVSTORE_SCRIPTS_MANIFEST_INDEX, all ? " (every unit)" : "");
    }
    return ok;
}

int
TorirsPack_SubmitScriptsMoved(
    const int32_t** out_ids,
    int* out_count)
{
    assert(out_ids);
    assert(out_count);
    *out_ids = g_ssc.moved;
    *out_count = g_ssc.moved_count;
    return g_ssc.moved_known;
}

/*
 * Compile through the resident handle (opened on the first call, or again
 * when the world's configuration is another): `listed` are the trusted list's
 * paths (NULL: none, a catch-up). 0 built, 1 a compile error (said), 2 the
 * compiler did not open or the outputs did not write. `*out_moved` 0 when no
 * script, unit row, script.dbg or info moved.
 */
static int
submit_compile_resident(
    const char* content,
    const char* sources,
    const char* scripts,
    const char* rev,
    const struct submit_world* layout,
    const char* sscompile,
    const char* self,
    const char* const* listed,
    int listed_count,
    int catch_up,
    int* out_moved)
{
    char key[SUBMIT_PATH * 2];
    const struct SSC_ServiceResult* result = NULL;
    double started = submit_now();

    *out_moved = 1;
    free(g_ssc.moved);
    g_ssc.moved = NULL;
    g_ssc.moved_count = 0;
    g_ssc.moved_known = 0;
    snprintf(key, sizeof(key), "%s|%s|%s|%s", content, sources, scripts, sscompile);
    if( g_ssc.handle && strcmp(g_ssc.key, key) != 0 )
        TorirsPack_SubmitCompilerClose(1);
    if( !g_ssc.handle )
    {
        char packs[2 + SUBMIT_ROOTS][SUBMIT_PATH];
        const char* pack_list[2 + SUBMIT_ROOTS];
        int pack_count = 0;
        struct SSC_ServiceConfig config;

        snprintf(packs[pack_count], sizeof(packs[0]), "%s/pack/%s", content, rev);
        pack_list[pack_count] = packs[pack_count];
        pack_count++;
        snprintf(packs[pack_count], sizeof(packs[0]), "%s/configs/%s", content, rev);
        pack_list[pack_count] = packs[pack_count];
        pack_count++;
        for( int r = 0; r < layout->root_count; r++ )
        {
            snprintf(packs[pack_count], sizeof(packs[0]), "%s/%s", content, layout->roots[r]);
            pack_list[pack_count] = packs[pack_count];
            pack_count++;
        }
        memset(&config, 0, sizeof(config));
        config.content_root = content;
        config.sources_list = sources;
        config.packs = pack_list;
        config.pack_count = pack_count;
        config.state_dir = scripts;
        config.identity_file = sscompile;
        config.argv0 = self;
        snprintf(g_ssc.scripts, sizeof(g_ssc.scripts), "%s", scripts);
        g_ssc.handle = SSC_ServiceOpen(&config, 0, &result);
        if( !g_ssc.handle )
        {
            if( result )
            {
                submit_compiler_say(result);
                SSC_ServiceResultRelease(result);
            }
            printf("maped-world-pair: the script compiler did not open\n");
            memset(&g_ssc, 0, sizeof(g_ssc));
            return 2;
        }
        snprintf(g_ssc.key, sizeof(g_ssc.key), "%s", key);
        submit_compiler_say(result);
        submit_units_apply(result);
        g_ssc.publish_all = 1;
        /* The open compiled what moved since its state: the folder's outputs
         * are written whole once, and this build packs every script. */
        if( result->compiled_count > 0 || !g_ssc.outputs_current )
        {
            char why[512] = "";

            if( !SSC_ServiceSave(g_ssc.handle, SSC_SERVICE_SAVE_OUTPUTS, why, sizeof(why)) )
            {
                printf("maped-world-pair: the compiled scripts were not written: %s\n", why);
                TorirsPack_SubmitCompilerClose(0);
                return 2;
            }
        }
        g_ssc.outputs_current = 1;
        g_ssc.open_unpacked = result->compiled_count > 0;
        printf("maped-world-pair: the script compiler opened in %.2f s (%d unit(s) compiled)\n",
            submit_now() - started, result->compiled_count);
        started = submit_now();
    }
    g_ssc.last = NULL;
    result = SSC_ServiceBuild(g_ssc.handle, listed, listed_count, NULL, 0, catch_up ? SSC_SERVICE_CATCH_UP : 0);
    submit_compiler_say(result);
    if( result->status == SSC_SERVICE_OK )
    {
        submit_units_apply(result);
        g_ssc.last = result;
    }
    if( result->status != SSC_SERVICE_OK )
    {
        printf("maped-world-pair: the scripts did not compile\n");
        return result->status == SSC_SERVICE_COMPILE_ERROR ? 1 : 2;
    }
    if( !submit_compiler_write(result) )
    {
        printf("maped-world-pair: the compiled scripts were not written into %s\n", scripts);
        TorirsPack_SubmitCompilerClose(0);
        return 2;
    }
    *out_moved = result->changed_count || result->removed_count || result->unit_count || result->head_changed ||
                 result->info_changed || result->dbg_changed || g_ssc.open_unpacked;
    if( g_ssc.open_unpacked )
        g_ssc.publish_all = 1;
    /* The ids the pack build packs again (the rest are the previous
     * generation's); unknown after an open that compiled (packed whole). */
    if( !result->complete && !g_ssc.open_unpacked )
    {
        g_ssc.moved = malloc(((size_t)result->changed_count + (size_t)result->removed_count + 1) * sizeof(int32_t));
        assert(g_ssc.moved);
        for( int i = 0; i < result->changed_count; i++ )
            g_ssc.moved[g_ssc.moved_count++] = result->changed[i].id;
        for( int i = 0; i < result->removed_count; i++ )
            g_ssc.moved[g_ssc.moved_count++] = result->removed[i].id;
        g_ssc.moved_known = 1;
    }
    printf("maped-world-pair: scripts compiled in this process in %.3f s: %d unit(s), %d script(s) changed, "
           "%d removed\n",
        submit_now() - started, result->compiled_count, result->changed_count, result->removed_count);
    if( result->compiled_count )
        TorirsPack_Progress("scripts: %d unit(s) compiled, %d script(s) changed, %d removed", result->compiled_count,
            result->changed_count, result->removed_count);
    /* Until a build packs it. */
    if( *out_moved )
        g_ssc.open_unpacked = 1;
    return 0;
}

int
TorirsPack_Submit(
    int argc,
    char** argv,
    TorirsPack_CommandFn command)
{
    char content[SUBMIT_PATH] = "";
    char world[128] = "";
    char pair_out[SUBMIT_PATH] = "";
    char previous[SUBMIT_PATH] = "";
    char repo[SUBMIT_PATH] = "";
    char cache_base[SUBMIT_PATH] = "";
    char session[SUBMIT_PATH] = "";
    char scripts[SUBMIT_PATH] = "";
    char sscompile[SUBMIT_PATH] = "";
#ifdef _WIN32
    /* Windows has no python3 but the Store's alias, which may never answer. */
    char python[SUBMIT_PATH] = "python";
#else
    char python[SUBMIT_PATH] = "python3";
#endif
    /* --trusted: the caller (the development store's build service) knows
     * what changed and has said so to the build (cp_prevbuild_trust_changed):
     * no "nothing moved" walk of every step's stamps first. */
    int trusted = 0;
    int resident = 0;
    int snapshot = 0;
    int trusted_names_same = 0;
    int trusted_scripts_same = 0;
    /* --generation <session>: the development store's build (devstore.h):
     * --pair-previous holds only the previous build's state (pack.state and
     * its companions); the previous client and server are the session's
     * current generation, and the build publishes the next one. */
    char generation[SUBMIT_PATH] = "";
    char path[SUBMIT_PATH];
    char why[1024];
    struct submit_world layout;
    struct submit_argv ssc_args;
    struct submit_argv wm_args;
    struct submit_argv pk_args;
    char self[SUBMIT_PATH];
    char sources[SUBMIT_PATH];
    long long const began = submit_now_ns();
    double const started = submit_now();
    double mark;
    int skipped;
    int rc;
    int labelled;
    /* The tree's own revision (meta.ini [cache] rev_name): its pack folder is
     * generated against its base cache (make's PACK_REVCONFIG_OSRS243_ARGS). */
    char tree_rev[64] = "";
    /* --seed DIR: a session's FIRST generation (no generation before it)
     * follows DIR when it is a whole seed of this pack revconfig
     * (torirspack_seed.h, TorirsPack_SeedCheck); else it is built from
     * nothing. `seeded`: it does. */
    char seed_dir[SUBMIT_PATH] = "";
    int seeded = 0;

    assert(argv);
    assert(command);
    for( int i = 2; i < argc; i++ )
    {
        struct
        {
            const char* flag;
            char* out;
            size_t size;
        } const flags[] = {
            { "--content", content, sizeof(content) },
            { "--world", world, sizeof(world) },
            { "--pair-out", pair_out, sizeof(pair_out) },
            { "--pair-previous", previous, sizeof(previous) },
            { "--repo", repo, sizeof(repo) },
            { "--cache-base", cache_base, sizeof(cache_base) },
            { "--session", session, sizeof(session) },
            { "--scripts", scripts, sizeof(scripts) },
            { "--sscompile", sscompile, sizeof(sscompile) },
            { "--python", python, sizeof(python) },
            { "--generation", generation, sizeof(generation) },
            { "--seed", seed_dir, sizeof(seed_dir) },
        };
        int known = 0;
        if( strcmp(argv[i], "--trusted") == 0 )
        {
            trusted = 1;
            continue;
        }
        /* The build service's: the build keeps its hand-offs in this
         * process (torirspack_main.c g_res), and writes them too. */
        if( strcmp(argv[i], "--resident") == 0 )
        {
            resident = 1;
            continue;
        }
        if( strcmp(argv[i], "--snapshot") == 0 )
        {
            snapshot = 1;
            continue;
        }
        for( size_t f = 0; f < sizeof(flags) / sizeof(flags[0]); f++ )
        {
            if( strcmp(argv[i], flags[f].flag) == 0 && i + 1 < argc )
            {
                snprintf(flags[f].out, flags[f].size, "%s", argv[++i]);
                known = 1;
                break;
            }
        }
        if( !known )
        {
            submit_usage();
            return 2;
        }
    }
    if( !content[0] || !world[0] || !repo[0] || !cache_base[0] )
    {
        submit_usage();
        return 2;
    }
    submit_slashes(content);
    submit_slashes(repo);
    submit_slashes(cache_base);
    /* The refusals `make maped-world-pair` made, in its words. A labelled
     * revision (osrs243, osrs1) builds its own pair as a world does: the
     * pure client, its cache byte for byte (cp_client_crcs_check), and its
     * server half. */
    labelled = submit_labelled(world);
    if( labelled )
        snprintf(path, sizeof(path), "%s/pack/%s/pack_revconfig_%s.ini", content, world, world);
    else
        snprintf(path, sizeof(path), "%s/configs/%s/.revision", content, world);
    if( submit_kind(path) != 1 )
    {
        if( labelled )
            printf("maped-world-pair: %s has no pack revconfig (no pack/%s/pack_revconfig_%s.ini)\n", world, world,
                world);
        else
            printf("maped-world-pair: %s is not a world (no configs/%s/.revision)\n", world, world);
        return 2;
    }
    if( !pair_out[0] )
    {
        printf("maped-world-pair: MAPED_PAIR_OUT (the new pair's folder) is required\n");
        return 2;
    }
    submit_slashes(pair_out);
    snprintf(path, sizeof(path), "%s/server", pair_out);
    {
        char client[SUBMIT_PATH];
        snprintf(client, sizeof(client), "%s/client", pair_out);
        if( submit_kind(path) || submit_kind(client) )
        {
            printf("maped-world-pair: %s already holds a pair: every build writes a new folder\n", pair_out);
            return 2;
        }
    }
    /* <session>/pair/<generation>: the session folder is two up. */
    if( !session[0] )
    {
        char* slash;
        snprintf(session, sizeof(session), "%s", pair_out);
        for( int up = 0; up < 2; up++ )
        {
            slash = strrchr(session, '/');
            if( slash && slash != session )
                *slash = '\0';
        }
    }
    submit_slashes(session);
    if( !scripts[0] )
        snprintf(scripts, sizeof(scripts), "%s/scripts", session);
    submit_slashes(scripts);
    if( !sscompile[0] )
    {
        /* Beside this program (src/<objdir>/). */
        const char* slash = strrchr(argv[0], '/');
        const char* back = strrchr(argv[0], '\\');
        if( back && (!slash || back > slash) )
            slash = back;
#ifdef _WIN32
        snprintf(sscompile, sizeof(sscompile), "%.*ssscompile.exe", slash ? (int)(slash - argv[0] + 1) : 0, argv[0]);
#else
        snprintf(sscompile, sizeof(sscompile), "%.*ssscompile", slash ? (int)(slash - argv[0] + 1) : 0, argv[0]);
#endif
    }
    if( previous[0] )
    {
        char a[SUBMIT_PATH];
        char b[SUBMIT_PATH];
        submit_slashes(previous);
        snprintf(a, sizeof(a), "%s/client/pack.stamp", previous);
        snprintf(b, sizeof(b), "%s/pack.state", previous);
        snprintf(path, sizeof(path), "%s/server", previous);
        /* Followed only when it holds a complete pair (a generation build:
         * its state, and the session's current generation). */
        if( generation[0] )
        {
            if( submit_kind(b) != 1 || DevStore_Current(generation) == DEVSTORE_GEN_NONE )
                previous[0] = '\0';
        }
        else if( submit_kind(a) != 1 || submit_kind(path) != 2 || submit_kind(b) != 1 )
            previous[0] = '\0';
    }
    /* The session's first generation: the seed, when it is whole (it is
     * then followed as any build follows the one before), else nothing. */
    if( seed_dir[0] && !previous[0] && (!generation[0] || DevStore_Current(generation) == DEVSTORE_GEN_NONE) )
    {
        char ini[SUBMIT_PATH];

        submit_slashes(seed_dir);
        snprintf(ini, sizeof(ini), "%s/pack/%s/pack_revconfig_%s.ini", content, world, world);
        if( TorirsPack_SeedCheck(seed_dir, ini, why, sizeof(why)) )
        {
            snprintf(previous, sizeof(previous), "%s", seed_dir);
            seeded = 1;
            printf("maped-world-pair: the first generation follows the seed %s (read only)\n", seed_dir);
        }
        else
            printf("maped-world-pair: no seed followed (%s): the pair is built from nothing\n", why);
    }
    else if( !previous[0] && (!generation[0] || DevStore_Current(generation) == DEVSTORE_GEN_NONE) )
        printf("maped-world-pair: no generation before this one and no seed asked: the pair is built from "
               "nothing\n");
    {
        static const char* const ssc_dirs[] = { "src/serverscript", NULL };
        static const char* const pack_dirs[] = { "src/torirspack", "3rd/rscache/tools/cachepack", "3rd/rscache/src",
            NULL };
#ifdef _WIN32
        if( !GetModuleFileNameA(NULL, self, sizeof(self)) )
            snprintf(self, sizeof(self), "%s", argv[0]);
#else
        snprintf(self, sizeof(self), "%s", argv[0]);
#endif
        if( !submit_tool_check(sscompile, "sscompile", repo, ssc_dirs) )
            return 1;
        submit_tool_check(self, "torirspack", repo, pack_dirs);
    }
    if( !submit_world_layout(content, world, &layout, why, sizeof(why)) )
    {
        printf("maped-world-pair: %s\n", why);
        return 1;
    }

    /* Each step's arguments, first: the "no change" check asks each step's
     * stamp under them. */
    memset(&ssc_args, 0, sizeof(ssc_args));
    av_add(&ssc_args, sscompile);
    av_add(&ssc_args, "--sources");
    snprintf(sources, sizeof(sources), "%s/pack/%s/script.packsources", content, world);
    av_add(&ssc_args, sources);
    av_add(&ssc_args, "--out");
    av_add(&ssc_args, scripts);
    av_add(&ssc_args, "--pack");
    snprintf(path, sizeof(path), "%s/pack/%s", content, layout.rev);
    av_add(&ssc_args, path);
    av_add(&ssc_args, "--pack");
    snprintf(path, sizeof(path), "%s/configs/%s", content, layout.rev);
    av_add(&ssc_args, path);
    for( int r = 0; r < layout.root_count; r++ )
    {
        av_add(&ssc_args, "--pack");
        snprintf(path, sizeof(path), "%s/%s", content, layout.roots[r]);
        av_add(&ssc_args, path);
    }
    av_add(&ssc_args, "--content-root");
    av_add(&ssc_args, content);
    /* Last: what precedes it heads the compile's stamp. */
    av_add(&ssc_args, "--unchanged-stamp");
    snprintf(path, sizeof(path), "%s/sscompile.stamp", session);
    av_add(&ssc_args, path);

    /* A labelled revision's world map is its cache's: no step regenerates
     * it (wm_args stays empty and the step is skipped). */
    memset(&wm_args, 0, sizeof(wm_args));
    if( !labelled )
    {
        av_add(&wm_args, "--content");
        av_add(&wm_args, content);
        av_add(&wm_args, "--world");
        av_add(&wm_args, world);
        av_add(&wm_args, "--state");
        snprintf(path, sizeof(path), "%s/worldmap_regen.state", session);
        av_add(&wm_args, path);
        av_add(&wm_args, "--quiet");
    }

    /* The pack folder's generator, with the arguments `make
     * pack-revconfig-<name>` gives it: a world's (PACK_REVCONFIG_WORLD_ARGS
     * and `make-args <world> pack`), the tree's own revision's
     * (PACK_REVCONFIG_OSRS243_ARGS), another labelled revision's
     * (PACK_REVCONFIG_OSRS1_ARGS: read from its unpack). */
    snprintf(path, sizeof(path), "%s/meta.ini", content);
    submit_ini_get(path, "cache", "rev_name", tree_rev, sizeof(tree_rev));
    memset(&pk_args, 0, sizeof(pk_args));
    av_add(&pk_args, "--content");
    av_add(&pk_args, content);
    av_add(&pk_args, "--name");
    av_add(&pk_args, world);
    if( labelled && strcmp(world, tree_rev) == 0 )
    {
        av_add(&pk_args, "--pure");
        av_add(&pk_args, "--base");
        av_add(&pk_args, cache_base);
        av_add(&pk_args, "--scripts");
        snprintf(path, sizeof(path), "%s/server/scripts/build", content);
        av_add(&pk_args, path);
    }
    else if( !labelled )
    {
        av_add(&pk_args, "--pure");
        av_add(&pk_args, "--base");
        av_add(&pk_args, cache_base);
        av_add(&pk_args, "--client-revconfig");
        snprintf(path, sizeof(path), "%s/revconfig/%s/client_revconfig_%s.ini", repo, world, world);
        av_add(&pk_args, path);
        av_add(&pk_args, "--scripts");
        snprintf(path, sizeof(path), "%s/server/scripts/build_%s", content, world);
        av_add(&pk_args, path);
        av_add(&pk_args, "--wire");
        av_add(&pk_args, layout.rev);
        for( int r = 0; r < layout.root_count; r++ )
        {
            av_add(&pk_args, "--world-client");
            av_add(&pk_args, layout.roots[r]);
        }
        if( strcmp(layout.wide, "none") != 0 )
        {
            av_add(&pk_args, "--wide");
            av_add(&pk_args, layout.wide);
        }
    }
    av_add(&pk_args, "--force");

    /* Nothing any step reads moved since the previous good generation: no
     * generation is published, and the editor server reloads nothing (its
     * Submit says "no change"). A debugger launch with nothing edited is
     * this. */
    if( previous[0] && !trusted && !seeded )
    {
        mark = submit_now();
        if( submit_nothing_moved(previous, content, world, repo, cache_base, &ssc_args, &wm_args, &pk_args, scripts,
                why, sizeof(why)) )
        {
            if( submit_kind(pair_out) == 2 )
                submit_remove_tree(pair_out);
            printf("maped-world-pair: no change: nothing any step reads moved since %s (checked in %.2f s); "
                   "nothing is published\n",
                previous, submit_now() - mark);
            av_free(&ssc_args);
            av_free(&wm_args);
            av_free(&pk_args);
            return 0;
        }
        printf("maped-world-pair: building: %s (checked in %.2f s)\n", why, submit_now() - mark);
    }

    /* Under a trusted list: no listed file names other blocks than it did
     * (pack_revconfig_init would write the folder there), and none is a
     * script: sscompile reads nothing that moved either. */
    {
        int count = 0;
        const char* const* listed = trusted ? cp_prevbuild_trusted_paths(&count) : NULL;

        trusted_names_same = trusted && submit_blocks_unchanged(session, content, world);
        trusted_scripts_same = trusted_names_same;
        for( int i = 0; listed && i < count; i++ )
        {
            size_t n = strlen(listed[i]);

            /* What sscompile reads: scripts, constants, the column and varp
             * declarations, the varbits whose bases its carrier rule reads,
             * and the lists that name them. */
            if( (n >= 4 && strcmp(listed[i] + n - 4, ".rs2") == 0) ||
                (n >= 9 && strcmp(listed[i] + n - 9, ".constant") == 0) ||
                (n >= 8 && strcmp(listed[i] + n - 8, ".dbtable") == 0) ||
                (n >= 5 && strcmp(listed[i] + n - 5, ".varp") == 0) ||
                (n >= 7 && strcmp(listed[i] + n - 7, ".varbit") == 0) ||
                (n >= 18 && strcmp(listed[i] + n - 18, "varbit.packsources") == 0) ||
                (n >= 18 && strcmp(listed[i] + n - 18, "script.packsources") == 0) ||
                (n >= 19 && strcmp(listed[i] + n - 19, "dbtable.packsources") == 0) ||
                (n >= 16 && strcmp(listed[i] + n - 16, "varp.packsources") == 0) )
                trusted_scripts_same = 0;
        }
    }

    /* 1. The world's scripts (src/makefile torirsserver-scripts-%). */
    mark = submit_now();
    if( !submit_mkdirs(scripts) )
    {
        printf("maped-world-pair: cannot make %s\n", scripts);
        return 1;
    }
    if( resident )
    {
        /* The service's compiler: the listed files (it reads those it
         * compiles from and ignores the rest), or (no trusted list) a
         * catch-up. */
        int count = 0;
        const char* const* listed = trusted ? cp_prevbuild_trusted_paths(&count) : NULL;
        int moved = 1;

        rc = submit_compile_resident(content, sources, scripts, layout.rev, &layout, sscompile, self, listed, count,
            !trusted, &moved);
        trusted_scripts_same = rc == 0 && trusted && !moved;
    }
    else
    {
        free(g_ssc.moved);
        g_ssc.moved = NULL;
        g_ssc.moved_count = 0;
        g_ssc.moved_known = resident && trusted_scripts_same;
        rc = trusted_scripts_same ? 0 : submit_run(&ssc_args, NULL);
    }
    av_free(&ssc_args);
    if( rc != 0 )
    {
        if( rc < 0 )
            printf("maped-world-pair: cannot start %s\n", sscompile);
        printf("maped-world-pair: the scripts did not compile (sscompile exit %d)\n", rc);
        return 1;
    }
    printf("maped-world-pair: scripts compiled in %.2f s\n", submit_now() - mark);

    /* 2. The world map (tools/worldmap_regen.py); none on a labelled
     *    revision, whose world map is its cache's. */
    mark = submit_now();
    if( !submit_mkdirs(session) )
    {
        printf("maped-world-pair: cannot make %s\n", session);
        return 1;
    }
    snprintf(path, sizeof(path), "%s/worldmap_regen.stamp", session);
    if( labelled )
    {
        rc = 0;
        skipped = 1;
    }
    else
    {
        struct submit_listing before;
        char dir[SUBMIT_PATH];
        const char* dirs[1];

        memset(&before, 0, sizeof(before));
        snprintf(dir, sizeof(dir), "%s/worldmap/geography/%s", content, world);
        dirs[0] = dir;
        if( trusted )
            submit_listing_walk(dir, &before);
        rc = submit_generator(python, repo, "worldmap_regen.py", &wm_args, path, NULL, "worldmap_regen", &skipped);
        if( trusted && rc == 0 && !skipped )
            submit_listing_trust_moved(&before, dirs, 1, "worldmap_regen");
        else
            submit_listing_free(&before);
    }
    av_free(&wm_args);
    if( rc != 0 )
    {
        printf("maped-world-pair: the world map's regeneration failed (exit %d)\n", rc);
        return 1;
    }
    if( labelled )
        printf("maped-world-pair: world map: %s's own (a labelled revision's is its cache's)\n", world);
    else
        printf("maped-world-pair: world map %s in %.2f s\n",
            skipped ? "unchanged (nothing it reads moved; python not started)" : "regenerated", submit_now() - mark);

    /* 3. The pack folder (src/makefile PACK_REVCONFIG_INIT,
     *    PACK_REVCONFIG_WORLD_ARGS and `make-args <world> pack`). */
    mark = submit_now();
    {
        char stamp[SUBMIT_PATH];
        char log[SUBMIT_PATH];
        snprintf(stamp, sizeof(stamp), "%s/pack-revconfig.stamp", session);
        snprintf(log, sizeof(log), "%s/pack-revconfig.log", session);
        if( trusted_names_same )
        {
            /* The listed files name the blocks they named: the folder is the
             * one there (its stamp is asked again by a catch-up). */
            FILE* file = fopen(log, "wb");

            if( file )
            {
                fprintf(file, "pack_revconfig_init: the changed files name the records they named: left as it is\n");
                fclose(file);
            }
            skipped = 1;
            rc = 0;
        }
        else
        {
            struct submit_listing before;
            char dir[SUBMIT_PATH];
            const char* dirs[1];

            memset(&before, 0, sizeof(before));
            snprintf(dir, sizeof(dir), "%s/pack/%s", content, world);
            dirs[0] = dir;
            if( trusted )
                submit_listing_walk(dir, &before);
            rc = submit_generator(python, repo, "pack_revconfig_init.py", &pk_args, stamp, log,
                "pack_revconfig_init", &skipped);
            if( rc == 0 && trusted )
                submit_blocks_record(session);
            if( trusted && rc == 0 && !skipped )
                submit_listing_trust_moved(&before, dirs, 1, "pack_revconfig_init");
            else
                submit_listing_free(&before);
        }
        av_free(&pk_args);
        {
            size_t length = 0;
            char* text = submit_read_whole(log, &length);
            if( rc != 0 )
            {
                if( text )
                    fputs(text, stdout);
                printf("maped-world-pair: pack/%s did not regenerate (exit %d)\n", world, rc);
                free(text);
                return 1;
            }
            if( text && strchr(text, '\n') )
                *strchr(text, '\n') = '\0';
            printf("maped-world-pair: pack/%s regenerated: %s (%.2f s%s)\n", world, text ? text : "",
                submit_now() - mark, skipped ? ", python not started" : "");
            free(text);
        }
    }

    /* 4. The pair, in this process. */
    mark = submit_now();
    if( !submit_mkdirs(pair_out) )
    {
        printf("maped-world-pair: cannot make %s\n", pair_out);
        return 1;
    }
    {
        char ini[SUBMIT_PATH];
        char client[SUBMIT_PATH];
        char server[SUBMIT_PATH];
        char state[SUBMIT_PATH];
        char prev_client[SUBMIT_PATH];
        char prev_server[SUBMIT_PATH];
        char prev_state[SUBMIT_PATH];
        char* build[34];
        int n = 0;

        snprintf(ini, sizeof(ini), "%s/pack/%s/pack_revconfig_%s.ini", content, world, world);
        snprintf(client, sizeof(client), "%s/client", pair_out);
        snprintf(server, sizeof(server), "%s/server", pair_out);
        snprintf(state, sizeof(state), "%s/pack.state", pair_out);
        build[n++] = argv[0];
        build[n++] = "build";
        build[n++] = ini;
        build[n++] = "--exact";
        build[n++] = "--client-out";
        build[n++] = client;
        build[n++] = "--server-out";
        build[n++] = server;
        build[n++] = "--state";
        build[n++] = state;
        /* A labelled revision's build refuses a client group that is not its
         * cache's: read back from the cache, the refusal names the records
         * and keys. */
        if( labelled )
        {
            build[n++] = "--official";
            build[n++] = cache_base;
        }
        if( previous[0] && generation[0] && !seeded )
        {
            uint32_t current = DevStore_Current(generation);

            DevStore_HalfDir(generation, current, DEVSTORE_HALF_CLIENT, prev_client, sizeof(prev_client));
            DevStore_HalfDir(generation, current, DEVSTORE_HALF_SERVER, prev_server, sizeof(prev_server));
            snprintf(prev_state, sizeof(prev_state), "%s/pack.state", previous);
            build[n++] = "--previous-client";
            build[n++] = prev_client;
            build[n++] = "--previous-server";
            build[n++] = prev_server;
            build[n++] = "--previous-state";
            build[n++] = prev_state;
        }
        else if( previous[0] )
        {
            snprintf(prev_client, sizeof(prev_client), "%s/client", previous);
            snprintf(prev_server, sizeof(prev_server), "%s/server", previous);
            snprintf(prev_state, sizeof(prev_state), "%s/pack.state", previous);
            build[n++] = "--previous-client";
            build[n++] = prev_client;
            build[n++] = "--previous-server";
            build[n++] = prev_server;
            build[n++] = "--previous-state";
            build[n++] = prev_state;
        }
        build[n++] = "--scripts-dir";
        build[n++] = scripts;
        if( generation[0] )
        {
            build[n++] = "--generation";
            build[n++] = generation;
            build[n++] = "--client-base";
            build[n++] = cache_base;
            if( trusted_scripts_same )
                build[n++] = "--scripts-unchanged";
            if( resident )
                build[n++] = "--resident";
            if( resident && snapshot )
                build[n++] = "--snapshot";
        }
        build[n] = NULL;
        /* The command line, as make echoed it: what a log reader (and the
         * live end to end) reads to see which generation it followed. */
        printf("maped-world-pair: torirspack");
        for( int i = 1; i < n; i++ )
            printf(" %s", build[i]);
        printf("\n");
        fflush(stdout);
        rc = command(n, build);
        fflush(stdout);
        fflush(stderr);
        if( rc == 0 && generation[0] )
        {
            /* The generation is the pair: its halves are what the stamps
             * must agree on (the folders hold only what moved). */
            char gen_client[SUBMIT_PATH];
            char gen_server[SUBMIT_PATH];
            uint32_t current = DevStore_Current(generation);

            if( current != DEVSTORE_GEN_NONE )
            {
                char* check[5] = { argv[0], "stamp-check", gen_client, gen_server, NULL };

                DevStore_HalfDir(generation, current, DEVSTORE_HALF_CLIENT, gen_client, sizeof(gen_client));
                DevStore_HalfDir(generation, current, DEVSTORE_HALF_SERVER, gen_server, sizeof(gen_server));
                rc = command(4, check);
            }
        }
        else if( rc == 0 )
        {
            char* check[5] = { argv[0], "stamp-check", client, server, NULL };
            rc = command(4, check);
        }
        if( rc != 0 )
        {
            submit_remove_tree(pair_out);
            printf("maped-world-pair: the pair did not build: %s removed\n", pair_out);
            return 1;
        }
    }
    /* The stamps this generation was built under: the next Submit's "no
     * change" asks them (written before the editor server publishes it). */
    submit_keep_stamps(pair_out, session, content, world, repo, cache_base, sscompile, self, sources, began);
    /* What the compiler's open compiled is packed now. */
    if( resident )
        g_ssc.open_unpacked = 0;
    printf("maped-world-pair: pair built in %.2f s; the Submit's build took %.2f s\n", submit_now() - mark,
        submit_now() - started);
    return 0;
}
