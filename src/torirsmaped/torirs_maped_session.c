/*
 * Editor sessions: the session folder, its ports, its token and its state
 * files (torirs_maped_session.h). A plain unit: no server state, no wire.
 */

/* realpath() and kill() under a strict -std=c11 on glibc. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
/* rand_s() in MinGW's stdlib.h. */
#if defined(_WIN32) && !defined(_CRT_RAND_S)
#define _CRT_RAND_S
#endif

#include "torirs_maped_session.h"

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <fcntl.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <direct.h>
#include <io.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static const char* const k_port_names[TORIRSMAPED_SESSION_PORT_COUNT] = { "game", "js5", "io", "debug" };
static const char* const k_port_env[TORIRSMAPED_SESSION_PORT_COUNT] = {
    "TORIRSMAPED_LIVE_GAME_PORT",
    "TORIRSMAPED_LIVE_JS5_PORT",
    "TORIRSMAPED_LIVE_IO_PORT",
    "TORIRSMAPED_LIVE_DEBUG_PORT",
};

const char*
ToriRSMapEdSession_PortName(enum ToriRSMapEdSessionPort port)
{
    assert(port >= 0);
    assert(port < TORIRSMAPED_SESSION_PORT_COUNT);
    return k_port_names[port];
}

/** `path` resolved, with forward slashes. 0 when it does not exist. */
static int
session_resolve(
    const char* path,
    char* out,
    size_t out_size)
{
    char resolved[PATH_MAX];

#ifdef _WIN32
    DWORD const attributes = GetFileAttributesA(path);
    if( attributes == INVALID_FILE_ATTRIBUTES )
        return 0;
    if( !_fullpath(resolved, path, sizeof(resolved)) )
        return 0;
    for( char* c = resolved; *c; c++ )
    {
        if( *c == '\\' )
            *c = '/';
    }
#else
    if( !realpath(path, resolved) )
        return 0;
#endif
    {
        size_t length = strlen(resolved);
        /* "C:/x/" and "C:/x" are one folder. */
        while( length > 1 && resolved[length - 1] == '/' )
            resolved[--length] = '\0';
    }
    snprintf(out, out_size, "%s", resolved);
    return 1;
}

/** 1 when `a` and `b` name one path (case folded on Windows). */
static int
session_same_path(
    const char* a,
    const char* b)
{
#ifdef _WIN32
    return _stricmp(a, b) == 0;
#else
    return strcmp(a, b) == 0;
#endif
}

/** FNV-1a over the path (lower-cased on Windows, where case does not name). */
static uint32_t
session_path_hash(const char* path)
{
    uint32_t hash = 2166136261u;
    for( const char* c = path; *c; c++ )
    {
        unsigned char ch = (unsigned char)*c;
#ifdef _WIN32
        if( ch >= 'A' && ch <= 'Z' )
            ch = (unsigned char)(ch - 'A' + 'a');
#endif
        hash ^= ch;
        hash *= 16777619u;
    }
    return hash;
}

int
ToriRSMapEdSession_DirFor(
    const char* repo_root,
    const char* content_root,
    const char* world,
    char* out,
    size_t out_size,
    char* why,
    size_t why_size)
{
    char repo[TORIRSMAPED_SESSION_PATH];
    char content[TORIRSMAPED_SESSION_PATH];
    char own[TORIRSMAPED_SESSION_PATH + 32];
    char own_resolved[TORIRSMAPED_SESSION_PATH];

    assert(repo_root);
    assert(content_root);
    assert(world);
    assert(world[0]);
    assert(out);
    assert(why);

    if( !session_resolve(repo_root, repo, sizeof(repo)) )
    {
        snprintf(why, why_size, "the repository root %s does not exist", repo_root);
        return 0;
    }
    if( !session_resolve(content_root, content, sizeof(content)) )
    {
        snprintf(why, why_size, "the content tree %s does not exist", content_root);
        return 0;
    }
    snprintf(own, sizeof(own), "%s/OSRS-Content/osrs-content", repo);
    if( session_resolve(own, own_resolved, sizeof(own_resolved)) && session_same_path(own_resolved, content) )
        snprintf(out, out_size, "%s/build/sessions/%s", repo, world);
    else
        snprintf(out, out_size, "%s/build/sessions/%s@%08x", repo, world, (unsigned)session_path_hash(content));
    return 1;
}

/** mkdir -p. 1 when the folder exists afterwards. */
static int
session_mkdirs(const char* path)
{
    char partial[TORIRSMAPED_SESSION_PATH];
    size_t length = strlen(path);

    if( length >= sizeof(partial) )
        return 0;
    memcpy(partial, path, length + 1);
    for( size_t i = 1; i <= length; i++ )
    {
        if( partial[i] == '/' || partial[i] == '\\' || partial[i] == '\0' )
        {
            char const saved = partial[i];
            /* "C:" alone is a drive, not a folder to make. */
            if( !(i == 2 && partial[1] == ':') )
            {
                partial[i] = '\0';
#ifdef _WIN32
                (void)_mkdir(partial);
#else
                (void)mkdir(partial, 0755);
#endif
                partial[i] = saved;
            }
        }
    }
    {
        struct stat st;
        return stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR;
    }
}

int
ToriRSMapEdSession_AllocPorts(
    int* out,
    int count,
    char* why,
    size_t why_size)
{
#ifdef _WIN32
    SOCKET sockets[TORIRSMAPED_SESSION_PORT_COUNT * 2];
    WSADATA wsa;
#else
    int sockets[TORIRSMAPED_SESSION_PORT_COUNT * 2];
#endif
    int made = 0;
    int ok = 1;

    assert(out);
    assert(count > 0);
    assert(count <= (int)(sizeof(sockets) / sizeof(sockets[0])));
    assert(why);

#ifdef _WIN32
    /* Counted: the listener's own WSAStartup is not undone by ours. */
    if( WSAStartup(MAKEWORD(2, 2), &wsa) != 0 )
    {
        snprintf(why, why_size, "WSAStartup failed");
        return 0;
    }
#endif
    /* Every socket stays bound until all are, so the ports differ. */
    for( int i = 0; i < count && ok; i++ )
    {
        struct sockaddr_in address;
        socklen_t length = sizeof(address);

        sockets[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#ifdef _WIN32
        if( sockets[i] == INVALID_SOCKET )
#else
        if( sockets[i] < 0 )
#endif
        {
            snprintf(why, why_size, "socket(): %s", strerror(errno));
            ok = 0;
            break;
        }
        made = i + 1;
        memset(&address, 0, sizeof(address));
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if( bind(sockets[i], (struct sockaddr*)&address, sizeof(address)) != 0
            || getsockname(sockets[i], (struct sockaddr*)&address, &length) != 0 )
        {
            snprintf(why, why_size, "no free loopback port: %s", strerror(errno));
            ok = 0;
            break;
        }
        out[i] = ntohs(address.sin_port);
    }
    for( int i = 0; i < made; i++ )
    {
#ifdef _WIN32
        closesocket(sockets[i]);
#else
        close(sockets[i]);
#endif
    }
#ifdef _WIN32
    WSACleanup();
#endif
    return ok;
}

void
ToriRSMapEdSession_NewToken(char out[TORIRSMAPED_SESSION_TOKEN_LEN + 1])
{
    static const char hex[] = "0123456789abcdef";
    unsigned char bytes[TORIRSMAPED_SESSION_TOKEN_LEN / 2];
    size_t got = 0;

    assert(out);
#ifdef _WIN32
    for( size_t i = 0; i < sizeof(bytes); i++ )
    {
        unsigned int value = 0;
        if( rand_s(&value) != 0 )
            break;
        bytes[i] = (unsigned char)value;
        got++;
    }
#else
    {
        FILE* random = fopen("/dev/urandom", "rb");
        if( random )
        {
            got = fread(bytes, 1, sizeof(bytes), random);
            fclose(random);
        }
    }
#endif
    /* No system source: a token nobody can read off the disk is still
     * better than none, so fall back to the clock and the pid. */
    if( got < sizeof(bytes) )
    {
        unsigned long seed = (unsigned long)time(NULL) ^ ((unsigned long)clock() << 16);
#ifdef _WIN32
        seed ^= (unsigned long)GetCurrentProcessId() << 8;
#else
        seed ^= (unsigned long)getpid() << 8;
#endif
        for( size_t i = got; i < sizeof(bytes); i++ )
        {
            seed = seed * 1103515245ul + 12345ul;
            bytes[i] = (unsigned char)(seed >> 16);
        }
    }
    for( size_t i = 0; i < sizeof(bytes); i++ )
    {
        out[2 * i] = hex[bytes[i] >> 4];
        out[2 * i + 1] = hex[bytes[i] & 15];
    }
    out[TORIRSMAPED_SESSION_TOKEN_LEN] = '\0';
}

/** A port the environment pins (a test's own range), else 0. */
static int
session_env_port(const char* name)
{
    const char* value = getenv(name);
    int port;

    if( !value || !value[0] )
        return 0;
    port = atoi(value);
    return port > 0 && port < 65536 ? port : 0;
}

int
ToriRSMapEdSession_Prepare(
    struct ToriRSMapEdSessionInfo* info,
    const char* repo_root,
    const char* content_root,
    const char* world,
    int maped_port,
    int read_only,
    char* why,
    size_t why_size)
{
    int allocated[TORIRSMAPED_SESSION_PORT_COUNT];
    char logs[TORIRSMAPED_SESSION_PATH + 16];

    assert(info);
    assert(repo_root);
    assert(content_root);
    assert(world);
    assert(why);

    memset(info, 0, sizeof(*info));
    if( !world[0] || strlen(world) > TORIRSMAPED_SESSION_WORLD_MAX )
    {
        snprintf(why, why_size, "a session needs a revconfig name of 1 to %d characters (got \"%s\")",
            TORIRSMAPED_SESSION_WORLD_MAX, world);
        return 0;
    }
    snprintf(info->world, sizeof(info->world), "%s", world);
    if( !session_resolve(repo_root, info->repo_root, sizeof(info->repo_root)) )
    {
        snprintf(why, why_size, "the repository root %s does not exist", repo_root);
        return 0;
    }
    if( !session_resolve(content_root, info->content_root, sizeof(info->content_root)) )
    {
        snprintf(why, why_size, "the content tree %s does not exist", content_root);
        return 0;
    }
    if( !ToriRSMapEdSession_DirFor(info->repo_root, info->content_root, world, info->dir, sizeof(info->dir), why,
            why_size) )
        return 0;
    snprintf(logs, sizeof(logs), "%s/logs", info->dir);
    if( !session_mkdirs(logs) )
    {
        snprintf(why, why_size, "cannot make the session folder %s: %s", info->dir, strerror(errno));
        return 0;
    }
    info->read_only = read_only ? 1 : 0;
    info->maped_port = maped_port;
    if( !ToriRSMapEdSession_AllocPorts(allocated, TORIRSMAPED_SESSION_PORT_COUNT, why, why_size) )
        return 0;
    for( int i = 0; i < TORIRSMAPED_SESSION_PORT_COUNT; i++ )
    {
        int const pinned = session_env_port(k_port_env[i]);
        info->ports[i] = pinned ? pinned : allocated[i];
    }
    {
        /* A test that pins its token (to attach a debugger it scripted). */
        const char* token = getenv("TORIRSMAPED_LIVE_DEBUG_TOKEN");
        if( token && token[0] )
            snprintf(info->debug_token, sizeof(info->debug_token), "%s", token);
        else
            ToriRSMapEdSession_NewToken(info->debug_token);
    }
    return 1;
}

void
ToriRSMapEdSession_LockPath(
    const struct ToriRSMapEdSessionInfo* info,
    char* out,
    size_t out_size)
{
    assert(info);
    assert(info->dir[0]);
    assert(out);
    snprintf(out, out_size, "%s/session.lock", info->dir);
}

/** `text` as a JSON string body (quotes and backslashes escaped). */
static void
session_json_string(
    FILE* out,
    const char* text)
{
    fputc('"', out);
    for( const char* c = text; *c; c++ )
    {
        if( *c == '"' || *c == '\\' )
            fputc('\\', out);
        if( (unsigned char)*c < 0x20 )
            fprintf(out, "\\u%04x", (unsigned)(unsigned char)*c);
        else
            fputc(*c, out);
    }
    fputc('"', out);
}

/** Open `<dir>/<name>.tmp` for a whole-file write: owner-only when `secret`. */
static FILE*
session_open_temp(
    const struct ToriRSMapEdSessionInfo* info,
    const char* name,
    int secret,
    char* temp,
    size_t temp_size)
{
    FILE* out;

    snprintf(temp, temp_size, "%s/%s.tmp", info->dir, name);
#ifndef _WIN32
    if( secret )
    {
        mode_t const old = umask(077);
        out = fopen(temp, "wb");
        umask(old);
        if( out )
            (void)fchmod(fileno(out), 0600);
        return out;
    }
#else
    (void)secret;
#endif
    out = fopen(temp, "wb");
    return out;
}

/** Rename the finished temp over `<dir>/<name>`. */
static int
session_commit(
    const struct ToriRSMapEdSessionInfo* info,
    const char* name,
    const char* temp)
{
    char path[TORIRSMAPED_SESSION_PATH + 64];

    snprintf(path, sizeof(path), "%s/%s", info->dir, name);
#ifdef _WIN32
    /* rename() does not replace on Windows. */
    if( !MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) )
    {
        errno = EACCES;
        return 0;
    }
    return 1;
#else
    return rename(temp, path) == 0;
#endif
}

int
ToriRSMapEdSession_WriteState(
    const struct ToriRSMapEdSessionInfo* info,
    const struct ToriRSMapEdSessionState* state)
{
    char temp[TORIRSMAPED_SESSION_PATH + 64];
    FILE* out;

    assert(info);
    assert(info->dir[0]);
    assert(state);
    assert(state->server_state);

    out = session_open_temp(info, "session.json", 1, temp, sizeof(temp));
    if( !out )
        return 0;
    fprintf(out, "{\n  \"version\": 1,\n  \"world\": ");
    session_json_string(out, info->world);
    fprintf(out, ",\n  \"content_root\": ");
    session_json_string(out, info->content_root);
    fprintf(out, ",\n  \"repo_root\": ");
    session_json_string(out, info->repo_root);
    fprintf(out, ",\n  \"session_dir\": ");
    session_json_string(out, info->dir);
    fprintf(out, ",\n  \"read_only\": %s,\n", info->read_only ? "true" : "false");
    fprintf(out, "  \"pids\": { \"torirsmaped\": %d, \"torirsserver\": %d },\n", state->maped_pid,
        state->server_pid);
    fprintf(out, "  \"ports\": { \"maped\": %d", info->maped_port);
    for( int i = 0; i < TORIRSMAPED_SESSION_PORT_COUNT; i++ )
        fprintf(out, ", \"%s\": %d", k_port_names[i], info->ports[i]);
    fprintf(out, " },\n  \"debug\": { \"host\": \"127.0.0.1\", \"port\": %d, \"token\": ",
        info->ports[TORIRSMAPED_SESSION_PORT_DEBUG]);
    session_json_string(out, info->debug_token);
    fprintf(out, " },\n  \"pair_generation\": %u,\n  \"server\": ", (unsigned)state->pair_generation);
    session_json_string(out, state->server_state);
    fprintf(out, "\n}\n");
    if( fclose(out) != 0 || !session_commit(info, "session.json", temp) )
        return 0;

    out = session_open_temp(info, "ports.ini", 0, temp, sizeof(temp));
    if( !out )
        return 0;
    fprintf(out, "; This session's ports (torirsmaped/torirs_maped_session.h): allocated when it opened.\n");
    fprintf(out, "maped = %d\n", info->maped_port);
    for( int i = 0; i < TORIRSMAPED_SESSION_PORT_COUNT; i++ )
        fprintf(out, "%s = %d\n", k_port_names[i], info->ports[i]);
    if( fclose(out) != 0 || !session_commit(info, "ports.ini", temp) )
        return 0;

    out = session_open_temp(info, "debug.token", 1, temp, sizeof(temp));
    if( !out )
        return 0;
    fprintf(out, "%s\n", info->debug_token);
    if( fclose(out) != 0 || !session_commit(info, "debug.token", temp) )
        return 0;
    return 1;
}

void
ToriRSMapEdSession_Ended(const struct ToriRSMapEdSessionInfo* info)
{
    char path[TORIRSMAPED_SESSION_PATH + 32];

    /* null-sentinel: a teardown of a session never attached */
    if( !info || !info->dir[0] )
        return;
    snprintf(path, sizeof(path), "%s/session.json", info->dir);
    remove(path);
    snprintf(path, sizeof(path), "%s/debug.token", info->dir);
    remove(path);
}

int
ToriRSMapEdSession_PidAlive(int pid)
{
    if( pid <= 0 )
        return 0;
#ifdef _WIN32
    {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
        DWORD code = 0;
        int alive;
        if( !process )
            return GetLastError() == ERROR_ACCESS_DENIED;
        alive = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
        CloseHandle(process);
        return alive;
    }
#else
    return kill((pid_t)pid, 0) == 0 || errno == EPERM;
#endif
}

#ifdef _WIN32
#include <winioctl.h> /* FSCTL_SET_REPARSE_POINT */

/* A directory junction at `link_path` to the absolute directory `target`
 * (backslashes): the unprivileged directory link, a mount-point reparse
 * point. 1 on success. */
static int
session_junction(
    const char* target,
    const char* link_path)
{
    /* REPARSE_DATA_BUFFER's MountPointReparseBuffer arm (ntifs.h, which
     * MinGW's headers do not carry). */
    struct
    {
        DWORD tag;
        WORD data_length;
        WORD reserved;
        WORD substitute_offset;
        WORD substitute_length;
        WORD print_offset;
        WORD print_length;
        WCHAR path[TORIRSMAPED_SESSION_PATH * 2 + 8];
    } buffer;
    WCHAR wide[TORIRSMAPED_SESSION_PATH];
    HANDLE handle;
    DWORD returned = 0;
    int length;
    int ok;

    length = MultiByteToWideChar(CP_ACP, 0, target, -1, wide, TORIRSMAPED_SESSION_PATH);
    if( length <= 1 )
        return 0;
    length--; /* without the NUL */
    memset(&buffer, 0, sizeof(buffer));
    buffer.tag = IO_REPARSE_TAG_MOUNT_POINT;
    /* "\??\C:\dir" then NUL, then the print name "C:\dir" then NUL. */
    memcpy(buffer.path, L"\\??\\", 4 * sizeof(WCHAR));
    memcpy(buffer.path + 4, wide, (size_t)length * sizeof(WCHAR));
    buffer.substitute_length = (WORD)((length + 4) * sizeof(WCHAR));
    buffer.print_offset = (WORD)(buffer.substitute_length + sizeof(WCHAR));
    memcpy(buffer.path + length + 5, wide, (size_t)length * sizeof(WCHAR));
    buffer.print_length = (WORD)(length * sizeof(WCHAR));
    buffer.data_length = (WORD)(4 * sizeof(WORD) + buffer.print_offset + buffer.print_length + sizeof(WCHAR));

    if( !CreateDirectoryA(link_path, NULL) )
        return 0;
    handle = CreateFileA(link_path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if( handle == INVALID_HANDLE_VALUE )
    {
        RemoveDirectoryA(link_path);
        return 0;
    }
    ok = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, &buffer, 8 + buffer.data_length, NULL, 0, &returned,
             NULL)
         != 0;
    CloseHandle(handle);
    if( !ok )
        RemoveDirectoryA(link_path);
    return ok;
}
#endif

int
ToriRSMapEdSession_LinkDirectory(
    const char* target,
    const char* link_path)
{
    assert(target);
    assert(link_path);
#ifdef _WIN32
    {
        typedef BOOLEAN(WINAPI * CreateSymbolicLinkFn)(LPCSTR, LPCSTR, DWORD);
        char native[TORIRSMAPED_SESSION_PATH];
        HMODULE const kernel = GetModuleHandleA("kernel32.dll");
        CreateSymbolicLinkFn create = NULL;

        /* The target is stored verbatim and Windows does not resolve '/' in it. */
        snprintf(native, sizeof(native), "%s", target);
        for( char* c = native; *c; c++ )
        {
            if( *c == '/' )
                *c = '\\';
        }
        if( kernel )
            create = (CreateSymbolicLinkFn)(void (*)(void))GetProcAddress(kernel, "CreateSymbolicLinkA");
        /* 0x1 directory, 0x2 unprivileged (Developer Mode). */
        if( create && create(link_path, native, 0x1 | 0x2) )
            return 1;
        if( session_junction(native, link_path) )
            return 1;
        errno = EACCES;
        return 0;
    }
#else
    return symlink(target, link_path) == 0;
#endif
}

static void
session_build_lock_path(
    const struct ToriRSMapEdSessionInfo* info,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "%s/build/sessions/.build.lock", info->repo_root);
}

static int
session_own_pid(void)
{
#ifdef _WIN32
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}

int
ToriRSMapEdSession_BuildLockTry(
    const struct ToriRSMapEdSessionInfo* info,
    int* holder)
{
    char path[TORIRSMAPED_SESSION_PATH + 64];
    int const me = session_own_pid();

    assert(info);
    assert(holder);
    *holder = 0;
    session_build_lock_path(info, path, sizeof(path));
    for( int attempt = 0; attempt < 2; attempt++ )
    {
        FILE* file;
        int pid = 0;
        int const fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
        if( fd >= 0 )
        {
            char text[32];
            int const length = snprintf(text, sizeof(text), "pid %d\n", me);
            (void)!write(fd, text, (size_t)length);
            close(fd);
            return 1;
        }
        file = fopen(path, "rb");
        if( file )
        {
            if( fscanf(file, "pid %d", &pid) != 1 )
                pid = 0;
            fclose(file);
        }
        if( pid == me )
            return 1;
        if( pid > 0 && ToriRSMapEdSession_PidAlive(pid) )
        {
            *holder = pid;
            return 0;
        }
        /* Its holder is gone (or the file is half written: one more look). */
        remove(path);
    }
    return 0;
}

void
ToriRSMapEdSession_BuildLockRelease(const struct ToriRSMapEdSessionInfo* info)
{
    char path[TORIRSMAPED_SESSION_PATH + 64];
    FILE* file;
    int pid = 0;

    /* null-sentinel: a teardown */
    if( !info )
        return;
    session_build_lock_path(info, path, sizeof(path));
    file = fopen(path, "rb");
    if( !file )
        return;
    if( fscanf(file, "pid %d", &pid) != 1 )
        pid = 0;
    fclose(file);
    if( pid == session_own_pid() )
        remove(path);
}
