/* platform/run_file.h on Windows. A file that is opened without sharing is locked: it is the
 * process's until that is gone, however it went. */
#include "mem/torirs_mem.h"
#include "platform/run_file.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <windows.h>

struct RunFile
{
    char path[768];
    HANDLE file;
    HANDLE mapping;
    void* memory;
    size_t size;
    long long written;
};

static HANDLE
open_unshared(
    char const* path,
    DWORD creation)
{
    return CreateFileA(
        path, GENERIC_READ | GENERIC_WRITE, 0, NULL, creation, FILE_ATTRIBUTE_NORMAL, NULL);
}

/* Windows counts in 100 ns, from 1601 on. */
static long long
read_write_time(HANDLE file)
{
    FILETIME time = { 0 };

    if( !GetFileTime(file, NULL, NULL, &time) )
        return 0;
    return (long long)((((uint64_t)time.dwHighDateTime << 32) | time.dwLowDateTime) / 10000000u) -
           11644473600ll;
}

/* `size` is the file's from here on; what it had less is zeros. */
static struct RunFile*
map_file(
    char const* path,
    HANDLE file,
    size_t size)
{
    struct RunFile* const run = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*run));

    assert(run);
    snprintf(run->path, sizeof(run->path), "%s", path);
    run->file = file;
    run->size = size;
    run->written = read_write_time(file);
    if( size > 0 )
        run->mapping = CreateFileMappingA(file, NULL, PAGE_READWRITE, 0, (DWORD)size, NULL);
    if( run->mapping )
        run->memory = MapViewOfFile(run->mapping, FILE_MAP_WRITE, 0, 0, size);
    return run;
}

struct RunFile*
RunFile_CreateLocked(
    char const* path,
    size_t size)
{
    HANDLE const file = open_unshared(path, CREATE_NEW);
    struct RunFile* run;

    assert(size > 0);
    if( file == INVALID_HANDLE_VALUE )
        return NULL;
    run = map_file(path, file, size);
    if( run->memory )
        return run;
    RunFile_CloseAndDelete(run);
    return NULL;
}

struct RunFile*
RunFile_OpenAbandoned(char const* path)
{
    HANDLE const file = open_unshared(path, OPEN_EXISTING);

    return file != INVALID_HANDLE_VALUE ? map_file(path, file, GetFileSize(file, NULL)) : NULL;
}

void*
RunFile_GetMemory(
    struct RunFile* file,
    size_t size)
{
    assert(file);
    return file->size == size ? file->memory : NULL;
}

long long
RunFile_GetWriteTime(struct RunFile const* file)
{
    assert(file);
    return file->written;
}

/* An open file cannot be deleted here: it is closed first. */
void
RunFile_CloseAndDelete(struct RunFile* file)
{
    if( !file )
        return;
    if( file->memory )
        UnmapViewOfFile(file->memory);
    if( file->mapping )
        CloseHandle(file->mapping);
    CloseHandle(file->file);
    (void)DeleteFileA(file->path);
    ToriMem_Free(ToriMem_Process(), file);
}
