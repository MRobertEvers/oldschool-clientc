#ifndef SRC_TORIRSMAPED_TORIRS_MAPED_DIRLIST_H
#define SRC_TORIRSMAPED_TORIRS_MAPED_DIRLIST_H

/*
 * A directory listing that says, per entry, whether it is a folder and --
 * where the platform hands them over with the name -- its size and its
 * full-resolution mtime, so a walk of the content tree needs no stat per file
 * (the catalog's sweep and the editor links' walk). Header-only: the catalog
 * is compiled into torirs_maped.c and the links also alone into their test.
 *
 *   Windows  FindFirstFileExA(FindExInfoBasic, FIND_FIRST_EX_LARGE_FETCH): the
 *            size and the FILETIME (100 ns) of every entry come with the
 *            listing. A stat per entry made the owner's 100,000-entry tree a
 *            1.4-2.2 s walk; msvcrt's stat states whole seconds besides.
 *   POSIX    readdir: the kind from d_type where the file system says it, the
 *            size and mtime from a stat the caller makes for the entries it
 *            keeps (TRDir_Stat).
 *
 * Every mtime here is nanoseconds since 1970 at the platform's full
 * resolution (the packers' rule, docs/PACK_REVCONFIG.md "A build that follows another"),
 * the same number from a listing and from TRDir_Stat.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dirent.h>
#endif

struct TRDirEntry
{
    const char* name;
    /** 1 a folder, 0 not, -1 unknown (TRDir_Stat says). */
    int is_dir;
    /** 1 when `size` and `mtime_ns` came with the listing. */
    int have_stat;
    int64_t size;
    int64_t mtime_ns;
};

struct TRDirList
{
#if defined(_WIN32)
    HANDLE handle;
    WIN32_FIND_DATAA data;
    int first;
#else
    DIR* dir;
#endif
};

#if defined(_WIN32)
static inline int64_t
TRDir_FiletimeNs(const FILETIME* time)
{
    uint64_t const ticks = ((uint64_t)time->dwHighDateTime << 32) | time->dwLowDateTime;
    return ((int64_t)ticks - 116444736000000000LL) * 100;
}
#endif

/** Open `path` for listing. 0 when it is no folder that can be listed. */
static inline int
TRDir_Open(
    struct TRDirList* list,
    const char* path)
{
#if defined(_WIN32)
    char pattern[2200];
    snprintf(pattern, sizeof(pattern), "%s/*", path);
    list->handle = FindFirstFileExA(
        pattern, FindExInfoBasic, &list->data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    list->first = 1;
    return list->handle != INVALID_HANDLE_VALUE;
#else
    list->dir = opendir(path);
    return list->dir != NULL;
#endif
}

/** The next entry ("." and ".." included, as readdir gives them); 0 at the
 *  end. `out->name` lives until the next call. */
static inline int
TRDir_Next(
    struct TRDirList* list,
    struct TRDirEntry* out)
{
#if defined(_WIN32)
    if( !list->first && !FindNextFileA(list->handle, &list->data) )
        return 0;
    list->first = 0;
    out->name = list->data.cFileName;
    /* A link (junction, symlink) is followed by a stat, as readdir's caller
     * would: the listing describes the link itself. */
    if( list->data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT )
    {
        out->is_dir = -1;
        out->have_stat = 0;
        out->size = 0;
        out->mtime_ns = 0;
        return 1;
    }
    out->is_dir = (list->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
    out->have_stat = 1;
    out->size = (int64_t)(((uint64_t)list->data.nFileSizeHigh << 32) | list->data.nFileSizeLow);
    out->mtime_ns = TRDir_FiletimeNs(&list->data.ftLastWriteTime);
    return 1;
#else
    struct dirent* entry = readdir(list->dir);
    if( !entry )
        return 0;
    out->name = entry->d_name;
    out->is_dir = -1;
#if defined(DT_DIR)
    if( entry->d_type == DT_DIR )
        out->is_dir = 1;
    else if( entry->d_type == DT_REG )
        out->is_dir = 0;
#endif
    out->have_stat = 0;
    out->size = 0;
    out->mtime_ns = 0;
    return 1;
#endif
}

static inline void
TRDir_Close(struct TRDirList* list)
{
#if defined(_WIN32)
    if( list->handle != INVALID_HANDLE_VALUE )
        FindClose(list->handle);
    list->handle = INVALID_HANDLE_VALUE;
#else
    if( list->dir )
        closedir(list->dir);
    list->dir = NULL;
#endif
}

/** The size, full-resolution mtime and kind of `path` (links followed).
 *  0 when it does not exist. */
static inline int
TRDir_Stat(
    const char* path,
    int64_t* out_size,
    int64_t* out_mtime_ns,
    int* out_is_dir)
{
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA data;
    if( !GetFileAttributesExA(path, GetFileExInfoStandard, &data) )
        return 0;
    if( data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT )
    {
        /* A link: what it points at (CreateFile follows it). */
        HANDLE handle = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        BY_HANDLE_FILE_INFORMATION info;
        int ok;
        if( handle == INVALID_HANDLE_VALUE )
            return 0;
        ok = GetFileInformationByHandle(handle, &info);
        CloseHandle(handle);
        if( !ok )
            return 0;
        *out_size = (int64_t)(((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow);
        *out_mtime_ns = TRDir_FiletimeNs(&info.ftLastWriteTime);
        *out_is_dir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
        return 1;
    }
    *out_size = (int64_t)(((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow);
    *out_mtime_ns = TRDir_FiletimeNs(&data.ftLastWriteTime);
    *out_is_dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
    return 1;
#else
    struct stat st;
    if( stat(path, &st) != 0 )
        return 0;
    *out_size = (int64_t)st.st_size;
#if defined(__APPLE__)
    *out_mtime_ns = (int64_t)st.st_mtimespec.tv_sec * 1000000000 + st.st_mtimespec.tv_nsec;
#else
    *out_mtime_ns = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
#endif
    *out_is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    return 1;
#endif
}

#endif
