/*
 * ToriRSServer_ListDir: a directory's entries with their kind, from the
 * listing (torirs_server_listdir.h says why: a stat per entry is a file open
 * on Windows).
 */

#include "torirs_server_listdir.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#endif

static int
dir_entry_compare(
    const void* a,
    const void* b)
{
    const struct ToriRSServer_DirEntry* ea = a;
    const struct ToriRSServer_DirEntry* eb = b;
    return strcmp(ea->name, eb->name);
}

/** Room for one more entry. */
static struct ToriRSServer_DirEntry*
dir_entry_push(
    struct ToriRSServer_DirEntry** entries,
    int* count,
    int* capacity)
{
    if( *count == *capacity )
    {
        int const grown = *capacity ? *capacity * 2 : 32;
        struct ToriRSServer_DirEntry* resized =
            ToriMem_Realloc(ToriMem_ServerContent(), *entries, (size_t)grown * sizeof(**entries));
        assert(resized);
        *entries = resized;
        *capacity = grown;
    }
    memset(&(*entries)[*count], 0, sizeof(**entries));
    return &(*entries)[(*count)++];
}

int
ToriRSServer_ListDir(
    const char* dir,
    struct ToriRSServer_DirEntry** out_entries)
{
    struct ToriRSServer_DirEntry* entries = NULL;
    int count = 0;
    int capacity = 0;

    assert(dir);
    assert(out_entries);
#ifdef _WIN32
    {
        char pattern[MAX_PATH + 4];
        WIN32_FIND_DATAA data;
        HANDLE find;

        if( snprintf(pattern, sizeof(pattern), "%s/*", dir) >= (int)sizeof(pattern) )
            return -1;
        /* Basic info (no 8.3 names) and large fetches: the listing is the
         * whole cost of the walk now. */
        find = FindFirstFileExA(pattern, FindExInfoBasic, &data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
        if( find == INVALID_HANDLE_VALUE )
            return -1;
        do
        {
            struct ToriRSServer_DirEntry* entry;
            if( strcmp(data.cFileName, ".") == 0 || strcmp(data.cFileName, "..") == 0 )
                continue;
            entry = dir_entry_push(&entries, &count, &capacity);
            snprintf(entry->name, sizeof(entry->name), "%s", data.cFileName);
            /* A junction or a folder symlink carries the directory bit too:
             * walked, as stat() following it walked it. */
            entry->is_dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        } while( FindNextFileA(find, &data) );
        FindClose(find);
    }
#else
    {
        DIR* d = opendir(dir);
        struct dirent* ent;

        if( !d )
            return -1;
        while( (ent = readdir(d)) != NULL )
        {
            struct ToriRSServer_DirEntry* entry;
            int known = 0;
            if( strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0 )
                continue;
            entry = dir_entry_push(&entries, &count, &capacity);
            snprintf(entry->name, sizeof(entry->name), "%s", ent->d_name);
#if defined(DT_DIR) && defined(DT_REG)
            if( ent->d_type == DT_DIR || ent->d_type == DT_REG )
            {
                entry->is_dir = ent->d_type == DT_DIR;
                known = 1;
            }
#endif
            if( !known )
            {
                /* The listing does not say (DT_UNKNOWN, a symlink): ask. */
                char path[1024];
                struct stat st;
                snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
                entry->is_dir = stat(path, &st) == 0 && (st.st_mode & S_IFDIR) != 0;
            }
        }
        closedir(d);
    }
#endif
    if( count > 1 )
        qsort(entries, (size_t)count, sizeof(*entries), dir_entry_compare);
    *out_entries = entries;
    return count;
}

void
ToriRSServer_ListDirFree(struct ToriRSServer_DirEntry* entries)
{
    ToriMem_Free(ToriMem_ServerContent(), entries);
}
