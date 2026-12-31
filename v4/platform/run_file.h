#ifndef V4_PLATFORM_RUN_FILE_H
#define V4_PLATFORM_RUN_FILE_H

/* A file that is written as memory, so that the system keeps what is in it when the process dies,
 * and that belongs to one process: another can only open it when that one is gone. */
#include <stdbool.h>
#include <stddef.h>

struct RunFile;

/* A new one, full of zeros. NULL: it cannot be written there. */
struct RunFile*
RunFile_CreateLocked(
    char const* path,
    size_t size);
/* One that a dead process has left. NULL: its process lives, or it cannot be read. */
struct RunFile*
RunFile_OpenAbandoned(char const* path);
/* Its bytes. NULL: it has another size than this. */
void*
RunFile_GetMemory(
    struct RunFile* file,
    size_t size);
/* When it was last written: seconds since 1970. */
long long
RunFile_GetWriteTime(struct RunFile const* file);
/* Closes it and takes it from the disk. NULL is fine. */
void
RunFile_CloseAndDelete(struct RunFile* file);

#endif
