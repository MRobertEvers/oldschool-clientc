#ifndef RSCACHE_DIRKIND_H
#define RSCACHE_DIRKIND_H

/*
 * What a directory listing says an entry is, so a walk over the content tree
 * need not stat() every entry to learn whether to descend into it.
 *
 * 1 a directory, 0 a regular file, -1 the listing does not say: a symbolic
 * link, a junction or other reparse point, or a platform whose listing
 * carries no type. On -1 the caller asks stat() (RSCache_EntryKindsIsDir),
 * which follows links, as every walk did before.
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
    (void)handle;
    if( entry->d_type == DT_DIR )
        return 1;
    if( entry->d_type == DT_REG )
        return 0;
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
