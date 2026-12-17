#ifndef RSCACHE_DIRKIND_H
#define RSCACHE_DIRKIND_H

/*
 * What a directory listing says an entry is, so a walk over the content tree
 * need not stat() every entry to learn whether to descend into it.
 *
 * 1 a directory, 0 a regular file, -1 the listing does not say: a junction
 * or other reparse point on Windows, or a platform whose listing carries no
 * type. On -1 the caller asks stat() (RSCache_EntryKindsIsDir), which follows
 * links, as every walk did before. A symbolic link (or an entry of unknown
 * type) on POSIX is followed here with fstatat() on the open directory: the
 * kind of a link's target. Not stat(): a following build notes every stat()
 * of the content tree as a read of that file (torirspack_track.c), and a
 * tree whose files are links (the live end to end's mirror) then had every
 * walked file -- each .rs2 -- in the session's reads, so any edit rebuilt the
 * whole pair (2026-12-13: a script Submit 120 s instead of seconds).
 *
 * glibc and the BSDs give d_type. MinGW's readdir gives none, but it is
 * _findfirst/_findnext underneath, and the DIR it returns keeps the entry it
 * just read in dd_dta (<dirent.h> declares it): the attributes the
 * enumeration already fetched. Without them every entry cost an msvcrt
 * stat(), which is FindFirstFile + FindClose on the one path, ~25 us each
 * (measured 2026-12-13 over the 350,000 files of a content checkout: 8.9 s
 * of stat() against 0.7 s for the listing itself).
 *
 * Call it right after readdir() returned `entry` from `handle`, before the
 * next readdir() on that handle.
 */

#include <assert.h>
#include <dirent.h>

#if defined(DT_DIR)
#include <fcntl.h>
#include <sys/stat.h>
#endif

#if defined(_WIN32) && !defined(DT_DIR)
#include <io.h>

/* winnt.h's FILE_ATTRIBUTE_REPARSE_POINT, without pulling in windows.h. */
#define RSCACHE_DIRKIND_REPARSE_POINT 0x400
#endif

static inline int
RSCache_DirEntryKind(
    DIR* handle,
    const struct dirent* entry)
{
    assert(handle);
    assert(entry);
#if defined(DT_DIR)
    if( entry->d_type == DT_DIR )
        return 1;
    if( entry->d_type == DT_REG )
        return 0;
    if( entry->d_type == DT_LNK || entry->d_type == DT_UNKNOWN )
    {
        struct stat info;

        if( fstatat(dirfd(handle), entry->d_name, &info, 0) == 0 )
        {
            if( S_ISDIR(info.st_mode) )
                return 1;
            if( S_ISREG(info.st_mode) )
                return 0;
        }
    }
    return -1;
#elif defined(_WIN32)
    unsigned attrib = (unsigned)handle->dd_dta.attrib;

    (void)entry;
    if( attrib & RSCACHE_DIRKIND_REPARSE_POINT )
        return -1;
    return (attrib & _A_SUBDIR) ? 1 : 0;
#else
    (void)handle;
    (void)entry;
    return -1;
#endif
}

#endif /* RSCACHE_DIRKIND_H */
