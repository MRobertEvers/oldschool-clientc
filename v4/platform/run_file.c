#include "platform/run_file.h"

#include "mem/torirs_mem.h"
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

struct RunFile
{
    char path[768];
    int file;
    void* memory;
    size_t size;
    long long written;
};

/* The system lets go of a lock with the process that had it. NULL: another one has it. */
static struct RunFile*
lock_and_map(
    char const* path,
    int file,
    size_t new_size)
{
    struct RunFile* run;
    struct stat about;

    if( flock(file, LOCK_EX | LOCK_NB) != 0 ||
        (new_size && ftruncate(file, (off_t)new_size) != 0) || fstat(file, &about) != 0 )
        return NULL;
    run = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*run));
    assert(run);
    snprintf(run->path, sizeof(run->path), "%s", path);
    run->file = file;
    run->size = (size_t)about.st_size;
    run->written = (long long)about.st_mtime;
    if( run->size > 0 )
        run->memory = mmap(NULL, run->size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    if( run->memory == MAP_FAILED )
        run->memory = NULL;
    return run;
}

struct RunFile*
RunFile_CreateLocked(
    char const* path,
    size_t size)
{
    int const file = open(path, O_RDWR | O_CREAT | O_EXCL, 0644);
    struct RunFile* const run = file >= 0 ? lock_and_map(path, file, size) : NULL;

    assert(size > 0);
    if( run && run->memory )
        return run;
    RunFile_CloseAndDelete(run);
    if( !run && file >= 0 )
        close(file);
    return NULL;
}

struct RunFile*
RunFile_OpenAbandoned(char const* path)
{
    int const file = open(path, O_RDWR);
    struct RunFile* const run = file >= 0 ? lock_and_map(path, file, 0) : NULL;

    if( !run && file >= 0 )
        close(file);
    return run;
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

void
RunFile_CloseAndDelete(struct RunFile* file)
{
    if( !file )
        return;
    if( file->memory )
        munmap(file->memory, file->size);
    unlink(file->path);
    close(file->file);
    ToriMem_Free(ToriMem_Process(), file);
}
