/*
 * `<dir>/.pack.lock`: see torirs_pack_lock.h. Moved here from
 * torirs_server_packcheck.c so torirspack can take the same lock without
 * linking the server.
 */
#include "torirs_pack_lock.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/file.h>
#include <unistd.h>
#endif

#ifdef _WIN32
/* Lock byte 0 of `handle`: first without waiting, then, after saying so,
 * waiting. 1 when held. */
static int
lock_wait(
    HANDLE handle,
    DWORD mode,
    const char* path,
    const char* who,
    const char* holder)
{
    OVERLAPPED overlapped;

    memset(&overlapped, 0, sizeof(overlapped));
    if( LockFileEx(handle, mode | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped) )
        return 1;
    if( GetLastError() != ERROR_LOCK_VIOLATION && GetLastError() != ERROR_IO_PENDING )
        return 0;
    fprintf(stderr, "%s: %s is held by %s; waiting for it to be released\n", who, path, holder);
    memset(&overlapped, 0, sizeof(overlapped));
    return LockFileEx(handle, mode, 0, 1, 0, &overlapped) ? 1 : 0;
}
#else
/* flock `fd`: first without waiting, then, after saying so, waiting. 1 when
 * held. */
static int
lock_wait(
    int fd,
    int mode,
    const char* path,
    const char* who,
    const char* holder)
{
    while( flock(fd, mode | LOCK_NB) != 0 )
    {
        if( errno == EINTR )
            continue;
        if( errno != EWOULDBLOCK && errno != EAGAIN )
            return 0;
        fprintf(stderr, "%s: %s is held by %s; waiting for it to be released\n", who, path,
                holder);
        while( flock(fd, mode) != 0 )
        {
            if( errno != EINTR )
                return 0;
        }
        return 1;
    }
    return 1;
}
#endif

long
ToriRSServer_PackLockShared(const char* pack_dir)
{
    static const char holder[] = "a build writing that directory";
    char path[1200];

    assert(pack_dir);
    snprintf(path, sizeof(path), "%s/.pack.lock", pack_dir);
#ifdef _WIN32
    {
        HANDLE handle = CreateFileA(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

        if( handle == INVALID_HANDLE_VALUE )
            return -1;
        if( !lock_wait(handle, 0, path, "torirsserver", holder) )
        {
            CloseHandle(handle);
            return -1;
        }
        return (long)(intptr_t)handle;
    }
#else
    {
        int fd = open(path, O_RDONLY);

        if( fd < 0 )
            return -1;
        if( !lock_wait(fd, LOCK_SH, path, "torirsserver", holder) )
        {
            close(fd);
            return -1;
        }
        return fd;
    }
#endif
}

long
ToriRSServer_PackLockExclusive(
    const char* dir,
    const char* who)
{
    static const char holder[] = "a server reading that directory, or another build writing it";
    char path[1200];

    assert(dir);
    assert(who);
    snprintf(path, sizeof(path), "%s/.pack.lock", dir);
#ifdef _WIN32
    {
        HANDLE handle = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

        if( handle == INVALID_HANDLE_VALUE )
            return -1;
        if( !lock_wait(handle, LOCKFILE_EXCLUSIVE_LOCK, path, who, holder) )
        {
            CloseHandle(handle);
            return -1;
        }
        return (long)(intptr_t)handle;
    }
#else
    {
        int fd = open(path, O_RDWR | O_CREAT, 0644);

        if( fd < 0 )
            return -1;
        if( !lock_wait(fd, LOCK_EX, path, who, holder) )
        {
            close(fd);
            return -1;
        }
        return fd;
    }
#endif
}

void
ToriRSServer_PackUnlock(long handle)
{
    if( handle < 0 )
        return;
#ifdef _WIN32
    CloseHandle((HANDLE)(intptr_t)handle);
#else
    close((int)handle);
#endif
}
