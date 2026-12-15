/* LD_PRELOAD shim: logs every path opened (open/openat/fopen and their 64
 * forms) that holds "configs/" or "_unpack/" to $OPENTRACE_LOG, one line per
 * open: "<pid> <path>". For the organized-layout proof only (package er; pk5 adds .generated.). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void
note(const char* path)
{
    const char* log;
    int fd;
    char line[4200];
    int n;
    static int (*real_open)(const char*, int, ...);

    if( !path || (!strstr(path, ".compack") && !strstr(path, ".names") && !strstr(path, "/tables/") && !strstr(path, "configs/")) )
        return;
    log = getenv("OPENTRACE_LOG");
    if( !log )
        return;
    if( !real_open )
        real_open = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, "open");
    n = snprintf(line, sizeof(line), "%d %s\n", (int)getpid(), path);
    fd = real_open(log, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if( fd >= 0 )
    {
        if( write(fd, line, (size_t)n) < 0 )
        {
        }
        close(fd);
    }
}

#define WRAP_OPEN(name)                                                     \
    int name(const char* path, int flags, ...)                              \
    {                                                                       \
        static int (*real)(const char*, int, ...);                          \
        mode_t mode = 0;                                                    \
        if( !real )                                                         \
            real = (int (*)(const char*, int, ...))dlsym(RTLD_NEXT, #name); \
        if( flags & (O_CREAT | O_TMPFILE) )                                 \
        {                                                                   \
            va_list ap;                                                     \
            va_start(ap, flags);                                            \
            mode = va_arg(ap, mode_t);                                      \
            va_end(ap);                                                     \
        }                                                                   \
        note(path);                                                         \
        return real(path, flags, mode);                                     \
    }

WRAP_OPEN(open)
WRAP_OPEN(open64)

#define WRAP_OPENAT(name)                                                        \
    int name(int dirfd, const char* path, int flags, ...)                        \
    {                                                                            \
        static int (*real)(int, const char*, int, ...);                          \
        mode_t mode = 0;                                                         \
        if( !real )                                                              \
            real = (int (*)(int, const char*, int, ...))dlsym(RTLD_NEXT, #name); \
        if( flags & (O_CREAT | O_TMPFILE) )                                      \
        {                                                                        \
            va_list ap;                                                          \
            va_start(ap, flags);                                                 \
            mode = va_arg(ap, mode_t);                                           \
            va_end(ap);                                                          \
        }                                                                        \
        note(path);                                                              \
        return real(dirfd, path, flags, mode);                                   \
    }

WRAP_OPENAT(openat)
WRAP_OPENAT(openat64)

#define WRAP_FOPEN(name)                                                             \
    FILE* name(const char* path, const char* how)                                    \
    {                                                                                \
        static FILE* (*real)(const char*, const char*);                              \
        if( !real )                                                                  \
            real = (FILE * (*)(const char*, const char*)) dlsym(RTLD_NEXT, #name);   \
        note(path);                                                                  \
        return real(path, how);                                                      \
    }

WRAP_FOPEN(fopen)
WRAP_FOPEN(fopen64)
