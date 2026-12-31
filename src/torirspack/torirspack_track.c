/*
 * The link-time wrappers that tell cachepack's read tracking (cp_prevbuild.h)
 * what this process reads: torirspack links with
 *
 *   -Wl,--wrap=fopen -Wl,--wrap=opendir -Wl,--wrap=<stat's symbol>
 *
 * (src/makefile, TORIRSPACK_WRAP), so every call in every object of the
 * packer -- cachepack, rscache, the server's input manifest -- comes here
 * first, and no reader can be left out by forgetting to report itself. A
 * file opened to be written is an output, not a read: only the "r" modes
 * without "+" are noted.
 */
#include "cp_prevbuild.h"

/* With the compile-time hooks in (cp_track_hook.h) these are not linked as
 * wrappers: --wrap is not given, and there is no __real_ to call. */
#ifndef CP_TRACK_HOOK

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

FILE* __real_fopen(const char* path, const char* mode);
DIR* __real_opendir(const char* path);

FILE*
__wrap_fopen(
    const char* path,
    const char* mode)
{
    if( mode && mode[0] == 'r' && !strchr(mode, '+') )
        cp_track_note(CP_READ_FILE, path);
    else
        cp_track_check_write(path);
    return __real_fopen(path, mode);
}

DIR*
__wrap_opendir(const char* path)
{
    cp_track_note(CP_READ_DIR, path);
    return __real_opendir(path);
}

#ifdef _WIN32
/* MinGW-w64 spells stat() as stat64i32 (sys/stat.h's asm label). */
int __real_stat64i32(const char* path, struct stat* info);

int
__wrap_stat64i32(
    const char* path,
    struct stat* info)
{
    cp_track_note(CP_READ_FILE, path);
    return __real_stat64i32(path, info);
}
#else
int __real_stat(const char* path, struct stat* info);

int
__wrap_stat(
    const char* path,
    struct stat* info)
{
    cp_track_note(CP_READ_FILE, path);
    return __real_stat(path, info);
}
#endif
#endif /* CP_TRACK_HOOK */
