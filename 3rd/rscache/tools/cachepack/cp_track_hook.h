#ifndef CP_TRACK_HOOK_H
#define CP_TRACK_HOOK_H

/*
 * The compile-time half of read tracking (cp_prevbuild.h), for a linker with
 * no --wrap (ld64, macOS): force-included into every source of the packer
 * (`-include cp_track_hook.h`, src/makefile's TORIRSPACK_HOOK), it routes
 * fopen, stat and opendir through cp_prevbuild.c, which notes the read and
 * calls the real function. On Linux and Windows the link-time wrappers
 * (src/torirspack/torirspack_track.c) do the same without touching a
 * source; either one is enough, and cp_track_works() says whether one is in.
 *
 * The system headers come first, so their declarations are the real ones;
 * after this, only calls in the packer's own code are rerouted.
 */

#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

#define CP_TRACK_HOOK 1

FILE*
cp_hook_fopen(
    const char* path,
    const char* mode);

DIR*
cp_hook_opendir(const char* path);

int
cp_hook_stat(
    const char* path,
    struct stat* info);

#ifndef CP_TRACK_HOOK_IMPL
#define fopen(path, mode) cp_hook_fopen((path), (mode))
#define opendir(path) cp_hook_opendir((path))
#define stat(path, info) cp_hook_stat((path), (info))
#endif

#endif
