#ifndef PLATFORM_TEST_POSIX_H
#define PLATFORM_TEST_POSIX_H

/*
 * What the editor's harness tests need of a POSIX host, on Windows too:
 * Winsock started and closed as the server's code expects its host to, a
 * sleep, the environment, a folder, and a child process (a Python peer, a
 * daemon) started without fork and stopped by its handle. Header-only: each
 * test is one program (test-live-reload, test-live-panel, test-editor-views).
 *
 * A child is a TestProc: a pid on POSIX, a process handle on Windows (what
 * _spawnvp answers); test_proc_stop ends it and reaps it.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <direct.h>
#include <windows.h>

typedef intptr_t TestProc;

static inline void
sock_startup(void)
{
    WSADATA wsa;

    if( WSAStartup(MAKEWORD(2, 2), &wsa) != 0 )
    {
        fprintf(stderr, "WSAStartup failed\n");
        exit(1);
    }
}
static inline void
sock_close(int fd)
{
    closesocket((SOCKET)fd);
}
static inline int
sock_readable(int fd, int timeout_ms)
{
    WSAPOLLFD p = { (SOCKET)fd, POLLIN, 0 };

    return WSAPoll(&p, 1, timeout_ms) > 0;
}
static inline void
test_sleep_ms(int ms)
{
    Sleep((DWORD)ms);
}
static inline void
test_setenv(const char* name, const char* value)
{
    _putenv_s(name, value);
}
static inline void
test_unsetenv(const char* name)
{
    _putenv_s(name, "");
}
static inline int
test_mkdir(const char* path)
{
    return _mkdir(path);
}
/** `arg` appended to `line` (of `size`, `*used` written) quoted the way the C
 *  runtime's argv parser reads it back: _spawnvp quotes nothing, so an empty
 *  argument vanished and one with a space split. */
static inline void
test_proc_quote(char* line, size_t size, size_t* used, const char* arg)
{
    size_t n = *used;
    if( n > 0 && n < size )
        line[n++] = ' ';
    if( n < size )
        line[n++] = '"';
    for( const char* c = arg;; c++ )
    {
        size_t slashes = 0;
        while( *c == '\\' )
        {
            slashes++;
            c++;
        }
        /* Backslashes are literal unless a quote (or the closing quote)
         * follows them: then each is doubled. */
        if( *c == '\0' || *c == '"' )
            slashes = slashes * 2 + (*c == '"');
        for( size_t i = 0; i < slashes && n < size; i++ )
            line[n++] = '\\';
        if( *c == '\0' )
            break;
        if( n < size )
            line[n++] = *c;
    }
    if( n < size )
        line[n++] = '"';
    assert(n < size);
    line[n] = '\0';
    *used = n;
}
/** `argv[0]` found on PATH (".exe" added), started with this process's
 *  folder and environment; -1 when it did not start. */
static inline TestProc
test_proc_spawn(char* const* argv)
{
    static char line[32768];
    size_t used = 0;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;

    for( int i = 0; argv[i]; i++ )
        test_proc_quote(line, sizeof(line), &used, argv[i]);
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    if( !CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process) )
        return -1;
    CloseHandle(process.hThread);
    return (TestProc)process.hProcess;
}
static inline void
test_proc_stop(TestProc proc)
{
    if( proc == -1 || proc == 0 )
        return;
    TerminateProcess((HANDLE)proc, 1);
    WaitForSingleObject((HANDLE)proc, INFINITE);
    CloseHandle((HANDLE)proc);
}
/** The interpreter of the tests' Python peers. */
#define TEST_PYTHON "python"
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

typedef pid_t TestProc;

static inline void
sock_startup(void)
{
}
static inline void
sock_close(int fd)
{
    close(fd);
}
static inline int
sock_readable(int fd, int timeout_ms)
{
    struct pollfd p = { fd, POLLIN, 0 };

    return poll(&p, 1, timeout_ms) > 0;
}
static inline void
test_sleep_ms(int ms)
{
    usleep((useconds_t)ms * 1000);
}
static inline void
test_setenv(const char* name, const char* value)
{
    setenv(name, value, 1);
}
static inline void
test_unsetenv(const char* name)
{
    unsetenv(name);
}
static inline int
test_mkdir(const char* path)
{
    return mkdir(path, 0755);
}
static inline TestProc
test_proc_spawn(char* const* argv)
{
    pid_t pid;
    if( posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) != 0 )
        return -1;
    return pid;
}
static inline void
test_proc_stop(TestProc proc)
{
    if( proc <= 0 )
        return;
    kill(proc, SIGTERM);
    waitpid(proc, NULL, 0);
}
#define TEST_PYTHON "python3"
#endif

#endif
